// The chapters' lengths asked ahead of the application (ChapterLengthsAhead.h): the paths a source is
// asked by, row by row, and the application's own text of the functions that form them, read from
// PipelineApp.cpp, which the rows were written against; a reading that asks every path from the last to
// the first, whatever a chapter answers; one reading at a time and none once one has run to its end; a
// reading ended between two chapters, by its owner alone, and waited for; an object that goes while its
// thread reads; the thread and another asker at once, in two chapters and in one; the process's own; and
// a process that ends with its thread in a read, which waits for that read.
// The asks are the test's but for the last, whose chapter is a pipe. The test needs no recording and no
// device: the copy that reads the pipe keeps the reader to its first backend, so nothing is started
// behind the one the pipe turns away.
// docs/gpu-backend-one-application-plan.md, unit 24b.
#include <fcntl.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "src/apps/hstream-cli/ChapterLengths.h"
#include "src/apps/hstream-cli/amd_sides/ChapterLengthsAhead.h"

namespace {
using hm::application::ChapterLength;
using hm::application::amd::ChapterLengthsAhead;
using hm::application::amd::ChapterPathsAsAsked;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

using Paths = std::vector<std::string>;

std::string Listed(const Paths& paths) {
  std::string listed;
  for (const std::string& path : paths)
    listed += (listed.empty() ? "[" : ", [") + path + "]";
  return listed.empty() ? "nothing" : listed;
}

// Waits until `so`, a minute at most: whether it came to be so.
bool Until(const std::function<bool()>& so) {
  const auto bound = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  while (!so()) {
    if (std::chrono::steady_clock::now() > bound)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

// A source as the application's parser leaves one: a type, whether it is enabled, its list and its `uri`,
// each absent where the text is null.
struct Source {
  NvDsSourceConfig config{};
  std::string list, uri;

  Source(NvDsSourceType type, bool enable, const char* list_text, const char* uri_text) {
    config.type = type;
    config.enable = enable;
    if (list_text) {
      list = list_text;
      config.uri_list = list.data();
    }
    if (uri_text) {
      uri = uri_text;
      config.uri = uri.data();
    }
  }
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;
};

Paths Asked(NvDsSourceType type, bool enable, const char* list, const char* uri) {
  const Source source(type, enable, list, uri);
  return ChapterPathsAsAsked(source.config);
}

// The paths of an enabled playlist with this list and no `uri`.
Paths OfList(const char* list) {
  return Asked(NV_DS_SOURCE_URI_MULTIPLE, true, list, nullptr);
}

void ExpectPaths(const Paths& asked, const Paths& expected, const std::string& what) {
  Expect(asked == expected, what + ": " + Listed(asked) + ", expected " + Listed(expected));
}

// The paths a source is asked by, as PipelineApp.cpp forms them (TheApplicationsText has its functions).
void TestThePaths() {
  // split_uri_list: the list split at `;`.
  ExpectPaths(OfList("file:///a/1.mp4;file:///a/2.mp4"), {"/a/1.mp4", "/a/2.mp4"}, "a list of two entries");
  ExpectPaths(OfList("file:///a/1.mp4"), {"/a/1.mp4"}, "a list of one entry");
  // The blanks at an entry's two ends go: the C library's blanks, a line's end among them.
  ExpectPaths(
      OfList("  file:///a/1.mp4 ;\tfile:///a/2.mp4\n; \r\n file:///a/3.mp4\v\f"),
      {"/a/1.mp4", "/a/2.mp4", "/a/3.mp4"},
      "blanks at the two ends of an entry");
  // A blank inside an entry stays, as it is written and as an escape.
  ExpectPaths(OfList("file:///a/left 1.mp4"), {"/a/left 1.mp4"}, "a blank inside an entry");
  ExpectPaths(OfList(" file:///a/left 1.mp4 "), {"/a/left 1.mp4"}, "a blank inside an entry and at its ends");
  // An empty entry is left out, and so is one that is blanks alone.
  ExpectPaths(
      OfList(";;file:///a/1.mp4;; \t ;file:///a/2.mp4;"), {"/a/1.mp4", "/a/2.mp4"}, "empty entries and blank ones");
  // file_uri_to_path: an entry's escapes are read, and the path is the file's name as it is on the disk.
  ExpectPaths(OfList("file:///a/left%201.mp4"), {"/a/left 1.mp4"}, "an entry with an escaped blank");
  ExpectPaths(OfList("file:///a/100%25.mp4"), {"/a/100%.mp4"}, "an entry with an escaped percent sign");
  ExpectPaths(OfList("file:///a/%C3%A9t%C3%A9.mp4"), {"/a/\xc3\xa9t\xc3\xa9.mp4"}, "an entry with escaped bytes");
  ExpectPaths(OfList("file:///a/\xc3\xa9t\xc3\xa9.mp4"), {"/a/\xc3\xa9t\xc3\xa9.mp4"}, "the same bytes unescaped");
  ExpectPaths(OfList("file:///a/one%3Btwo.mp4"), {"/a/one;two.mp4"}, "an escaped semicolon is no split");
  ExpectPaths(OfList("file://localhost/a/1.mp4"), {"/a/1.mp4"}, "an entry that names this host");
  ExpectPaths(OfList("file:////a//1.mp4"), {"//a//1.mp4"}, "an entry's slashes stay as they are");
  // The sum of a source ends at the first entry that has no path: one that is no `file://` entry, by the
  // letters as they are written, or whose escapes do not read. The entries before it are asked.
  ExpectPaths(
      OfList("file:///a/1.mp4;/a/2.mp4;file:///a/3.mp4"), {"/a/1.mp4"}, "a plain path among the entries ends them");
  ExpectPaths(OfList("/a/1.mp4;file:///a/2.mp4"), {}, "a plain path as the first entry");
  ExpectPaths(OfList("FILE:///a/1.mp4"), {}, "the scheme in capitals");
  ExpectPaths(OfList("file:/a/1.mp4"), {}, "the scheme with one slash");
  ExpectPaths(OfList("http://host.example/a/1.mp4"), {}, "another scheme");
  ExpectPaths(
      OfList("file:///a/1.mp4;file:///a/cha%zzpter.mp4;file:///a/3.mp4"),
      {"/a/1.mp4"},
      "an escape that is no escape ends the entries");
  ExpectPaths(OfList("file:///a/b%2Fc.mp4;file:///a/3.mp4"), {}, "an escaped slash");
  ExpectPaths(OfList("file:///a/b%00c.mp4;file:///a/3.mp4"), {}, "an escaped NUL");
  ExpectPaths(OfList("file://;file:///a/3.mp4"), {}, "the scheme alone");
  // duration_for_source_ns: the source's `uri` where the list has no entry, taken as it stands.
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI, true, nullptr, "file:///a/one.mp4"),
      {"/a/one.mp4"},
      "the `uri` of a source without a list");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI_MULTIPLE, true, "", "file:///a/one.mp4"),
      {"/a/one.mp4"},
      "the `uri` behind an empty list");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI_MULTIPLE, true, " ; ;\t;", "file:///a/one.mp4"),
      {"/a/one.mp4"},
      "the `uri` behind a list of empty and blank entries");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI, true, nullptr, "file:///a/one;two.mp4"), {"/a/one;two.mp4"}, "the `uri` is not split");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI, true, nullptr, "file:///a/one.mp4 "),
      {"/a/one.mp4 "},
      "the `uri` keeps a blank at its end");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI, true, nullptr, " file:///a/one.mp4"),
      {},
      "and one at its beginning, which leaves no scheme");
  ExpectPaths(Asked(NV_DS_SOURCE_URI, true, nullptr, "/a/one.mp4"), {}, "a `uri` that is a plain path");
  ExpectPaths(Asked(NV_DS_SOURCE_URI, true, nullptr, ""), {}, "an empty `uri`");
  ExpectPaths(Asked(NV_DS_SOURCE_URI, true, nullptr, nullptr), {}, "neither a list nor a `uri`");
  ExpectPaths(Asked(NV_DS_SOURCE_URI_MULTIPLE, true, "", nullptr), {}, "an empty list and no `uri`");
  // A list with an entry is the source's: the `uri` is not asked beside it, nor where its entry has no path.
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI_MULTIPLE, true, "file:///a/1.mp4", "file:///a/other.mp4"),
      {"/a/1.mp4"},
      "a list with an entry, and a `uri`");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI_MULTIPLE, true, "/a/1.mp4", "file:///a/other.mp4"),
      {},
      "a list whose entry has no path, and a `uri`");
  // playback_horizon_ns: an enabled source of recorded files, and no other.
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI, true, "file:///a/1.mp4;file:///a/2.mp4", nullptr),
      {"/a/1.mp4", "/a/2.mp4"},
      "a source of one file with a list");
  ExpectPaths(
      Asked(NV_DS_SOURCE_URI_MULTIPLE, false, "file:///a/1.mp4", nullptr), {}, "a playlist that is not enabled");
  ExpectPaths(Asked(NV_DS_SOURCE_URI, false, nullptr, "file:///a/one.mp4"), {}, "a file that is not enabled");
  for (const NvDsSourceType other :
       {NV_DS_SOURCE_CAMERA_V4L2,
        NV_DS_SOURCE_RTSP,
        NV_DS_SOURCE_CAMERA_CSI,
        NV_DS_SOURCE_AUDIO_WAV,
        NV_DS_SOURCE_AUDIO_URI,
        NV_DS_SOURCE_ALSA_SRC,
        NV_DS_SOURCE_IPC})
    ExpectPaths(
        Asked(other, true, "file:///a/1.mp4", "file:///a/one.mp4"),
        {},
        "a source of another kind (" + std::to_string(static_cast<int>(other)) + ")");

  // A pipeline's sources, each by the same rule, in their order.
  const Source left(NV_DS_SOURCE_URI_MULTIPLE, true, "file:///a/l1.mp4;file:///a/l2.mp4", nullptr);
  const Source right(NV_DS_SOURCE_URI_MULTIPLE, true, "file:///a/r1.mp4", nullptr);
  const Source off(NV_DS_SOURCE_URI_MULTIPLE, false, "file:///a/off.mp4", nullptr);
  const NvDsSourceConfig sources[3] = {left.config, off.config, right.config};
  const auto all = ChapterPathsAsAsked(3, sources);
  Expect(
      all.size() == 3 && all[0] == Paths{"/a/l1.mp4", "/a/l2.mp4"} && all[1].empty() && all[2] == Paths{"/a/r1.mp4"},
      "three sources: the first's paths, none of the one that is off, the third's");
  const auto two = ChapterPathsAsAsked(2, sources);
  Expect(two.size() == 2 && two[0] == all[0] && two[1].empty(), "the first two of them, by the count");
  Expect(ChapterPathsAsAsked(0, sources).empty(), "no source by a count of nought");
  Expect(ChapterPathsAsAsked(2, nullptr).empty(), "no source where none is given");
}

std::string WithoutSpace(const std::string& text) {
  std::string out;
  for (const char c : text)
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
      out.push_back(c);
  return out;
}

// A function of the application's source, from the line that opens it to the line that closes it.
std::string FunctionOf(const std::string& code, const std::string& opening) {
  const size_t first = code.find("\n" + opening + "\n");
  if (first == std::string::npos || code.find("\n" + opening + "\n", first + 1) != std::string::npos)
    return "";
  const size_t last = code.find("\n}\n", first);
  return last == std::string::npos ? "" : code.substr(first + 1, last + 3 - (first + 1));
}

// The application's own text of what the side asks as. ChapterPathsAsAsked was written against these
// functions of PipelineApp.cpp, and the rows of this test against their statements: a change of one is
// read here first, and carried to the side where it changes a path that is asked, where a source's asks
// end, or the order the application asks in, which the reading's is the reverse of.
void TestTheApplicationsText(const char* source) {
  std::ifstream file(source);
  std::stringstream text;
  text << file.rdbuf();
  const std::string code = text.str();
  Expect(!code.empty(), std::string("the application's source is read: ") + source);
  const std::pair<const char*, const char*> functions[] = {
      {"std::vector<std::string> split_uri_list(const gchar* uri_list) {",
       R"(std::vector<std::string> split_uri_list(const gchar* uri_list) {
  std::vector<std::string> uris;
  if (!uri_list || !*uri_list) {
    return uris;
  }
  for (absl::string_view item : absl::StrSplit(uri_list, ';', absl::SkipEmpty())) {
    std::string uri(item);
    uri.erase(uri.begin(), std::find_if(uri.begin(), uri.end(), [](unsigned char c) { return !std::isspace(c); }));
    uri.erase(
        std::find_if(uri.rbegin(), uri.rend(), [](unsigned char c) { return !std::isspace(c); }).base(), uri.end());
    if (!uri.empty()) {
      uris.emplace_back(std::move(uri));
    }
  }
  return uris;
}
)"},
      {"std::optional<std::string> file_uri_to_path(const char* uri) {",
       R"(std::optional<std::string> file_uri_to_path(const char* uri) {
  if (!uri || !*uri || !g_str_has_prefix(uri, "file://")) {
    return std::nullopt;
  }
  GError* error = nullptr;
  gchar* filename = g_filename_from_uri(uri, nullptr, &error);
  if (error) {
    g_error_free(error);
  }
  if (!filename) {
    return std::nullopt;
  }
  std::string path(filename);
  g_free(filename);
  return path;
}
)"},
      {"uint64_t duration_for_file_uri_ns(const char* uri) {",
       R"(uint64_t duration_for_file_uri_ns(const char* uri) {
  std::optional<std::string> path = file_uri_to_path(uri);
  if (!path) {
    return GST_CLOCK_TIME_NONE;
  }
  hm::application::ChapterLength info = hm::application::RecordedChapterLength(*path);
  if (info.fps <= 0.0 || info.frame_count == 0) {
    return GST_CLOCK_TIME_NONE;
  }
  const double seconds = static_cast<double>(info.frame_count) / info.fps;
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return GST_CLOCK_TIME_NONE;
  }
  return static_cast<uint64_t>(seconds * static_cast<double>(GST_SECOND));
}
)"},
      {"uint64_t duration_for_source_ns(const NvDsSourceConfig& source_config) {",
       R"(uint64_t duration_for_source_ns(const NvDsSourceConfig& source_config) {
  std::vector<std::string> uris = split_uri_list(source_config.uri_list);
  if (uris.empty() && source_config.uri && *source_config.uri) {
    uris.emplace_back(source_config.uri);
  }
  if (uris.empty()) {
    return GST_CLOCK_TIME_NONE;
  }

  uint64_t total_ns = 0;
  for (const std::string& uri : uris) {
    uint64_t duration_ns = duration_for_file_uri_ns(uri.c_str());
    if (duration_ns == GST_CLOCK_TIME_NONE) {
      return GST_CLOCK_TIME_NONE;
    }
    total_ns += duration_ns;
  }
  return total_ns;
}
)"},
  };
  for (const auto& [opening, expected] : functions) {
    const std::string found = FunctionOf(code, opening);
    Expect(!found.empty(), std::string("the application has the function once: ") + opening);
    Expect(
        WithoutSpace(found) == WithoutSpace(expected),
        std::string("the function is the text the side was written against: ") + opening + "\n" + found);
  }
  // The playback horizon asks each of the pipeline's sources that is an enabled source of recorded files,
  // in their order, whatever an earlier source's sum came to.
  const std::string horizon =
      WithoutSpace(FunctionOf(code, "uint64_t PipelineApplication::playback_horizon_ns(AppCtx* app_ctx) const {"));
  Expect(!horizon.empty(), "the application has the playback horizon's function once");
  const std::string asks = WithoutSpace(R"(
  for (guint i = 0; i < app_ctx->config.num_source_sub_bins; ++i) {
    const NvDsSourceConfig& source_config = app_ctx->config.multi_source_config[i];
    if (!source_config.enable ||
        (source_config.type != NV_DS_SOURCE_URI && source_config.type != NV_DS_SOURCE_URI_MULTIPLE)) {
      continue;
    }
    enabled_uri_sources++;
    uint64_t source_duration_ns = duration_for_source_ns(source_config);
)");
  const size_t first = horizon.find(asks);
  Expect(
      first != std::string::npos && horizon.find(asks, first + 1) == std::string::npos,
      "the playback horizon asks the sources as the side was written against");
  Expect(
      horizon.find("duration_for_source_ns(") == horizon.rfind("duration_for_source_ns("),
      "and asks a source's sum in that one place");
}

// What a reading was asked, in the order of the asks, and what each path answers: 100 frames at 25 a second
// unless the test says otherwise.
struct Asks {
  std::mutex mutex;
  Paths asked;
  std::map<std::string, ChapterLength> lengths;

  ChapterLength operator()(const std::string& path) {
    std::lock_guard lock(mutex);
    asked.push_back(path);
    const auto found = lengths.find(path);
    return found == lengths.end() ? ChapterLength{25.0, 100} : found->second;
  }
  Paths Asked() {
    std::lock_guard lock(mutex);
    return asked;
  }
  ChapterLengthsAhead::Ask Ask() {
    return [this](const std::string& path) { return (*this)(path); };
  }
};

// A reading asks every path, from the last source's last to the first source's first, and is then done.
void TestAReading() {
  Asks asks;
  ChapterLengthsAhead ahead(asks.Ask());
  int owner = 0, other = 0;
  Expect(!ahead.Reading() && !ahead.Done(), "nothing reads before a reading is begun");
  ahead.End(&owner);
  ahead.End(nullptr);
  Expect(!ahead.Reading() && !ahead.Done() && asks.Asked().empty(), "an end with nothing begun is nothing");
  ahead.Begin(&owner, {{"/a/l1", "/a/l2", "/a/l3"}, {}, {"/a/r1", "/a/r2"}});
  Expect(ahead.Reading(), "a reading stands from its beginning");
  Expect(Until([&] { return ahead.Done(); }), "the reading runs to its end");
  ExpectPaths(asks.Asked(), {"/a/r2", "/a/r1", "/a/l3", "/a/l2", "/a/l1"}, "every path, from the last to the first");
  Expect(ahead.Reading(), "a reading that has run to its end stands until it is ended");
  // Another owner's end is not this reading's.
  ahead.End(&other);
  Expect(ahead.Reading(), "another owner ends nothing");
  ahead.End(&owner);
  Expect(!ahead.Reading() && ahead.Done(), "its owner ends it, and it stays done");
  // An end behind the end is nothing, by its owner or by nobody.
  ahead.End(&owner);
  ahead.End(nullptr);
  Expect(!ahead.Reading() && ahead.Done(), "an end behind the end is nothing");
  // Nothing is begun once a reading has run to its end: the lengths are the process's.
  ahead.Begin(&owner, {{"/b/1"}});
  Expect(!ahead.Reading(), "no reading is begun once one has run to its end");
  ahead.Begin(&other, {{"/b/2"}});
  Expect(!ahead.Reading(), "for another owner neither");
  ExpectPaths(asks.Asked(), {"/a/r2", "/a/r1", "/a/l3", "/a/l2", "/a/l1"}, "and nothing more is asked");
}

// Where no source has a path there is nothing to read ahead: no reading stands, and none is done.
void TestNothingToAsk() {
  Asks asks;
  ChapterLengthsAhead ahead(asks.Ask());
  int owner = 0;
  ahead.Begin(&owner, {});
  Expect(!ahead.Reading() && !ahead.Done(), "no sources: nothing is begun");
  ahead.Begin(&owner, {{}, {}});
  Expect(!ahead.Reading() && !ahead.Done(), "sources without a path: nothing is begun");
  // A reading can still be begun afterwards.
  ahead.Begin(&owner, {{}, {"/a/1"}});
  Expect(ahead.Reading() && Until([&] { return ahead.Done(); }), "a source with a path is read afterwards");
  ExpectPaths(asks.Asked(), {"/a/1"}, "its one path");
  // One source with a path is enough, whichever it is.
  Asks first;
  ChapterLengthsAhead of_the_first(first.Ask());
  of_the_first.Begin(&owner, {{"/a/1"}, {}});
  Expect(
      of_the_first.Reading() && Until([&] { return of_the_first.Done(); }),
      "a first source with a path is read where the last has none");
  ExpectPaths(first.Asked(), {"/a/1"}, "its one path");
}

// Every path is asked whatever a chapter answers: the application's sum of a source ends at a chapter
// without a length, and its other asks of a source's chapters do not.
void TestAChapterWithoutALength() {
  const std::pair<const char*, ChapterLength> without[] = {
      {"no frames", {25.0, 0}},
      {"no rate", {0.0, 100}},
      {"neither", {0.0, 0}},
      {"a rate below nought", {-25.0, 100}},
      {"a rate that is no number", {std::numeric_limits<double>::quiet_NaN(), 100}},
      {"a rate without bound", {std::numeric_limits<double>::infinity(), 100}},
  };
  for (const auto& [what, length] : without) {
    Asks asks;
    asks.lengths["/a/l2"] = length;
    asks.lengths["/a/r1"] = length;
    ChapterLengthsAhead ahead(asks.Ask());
    int owner = 0;
    ahead.Begin(&owner, {{"/a/l1", "/a/l2", "/a/l3"}, {"/a/r1"}});
    Expect(Until([&] { return ahead.Done(); }), std::string(what) + ": the reading runs to its end");
    ExpectPaths(
        asks.Asked(), {"/a/r1", "/a/l3", "/a/l2", "/a/l1"}, std::string(what) + ": every path is asked all the same");
  }
}

// A door a thread waits at until it is opened, and whether a thread has come to it.
struct Door {
  std::mutex mutex;
  std::condition_variable changed;
  bool open = false;
  std::atomic<int> waiting{0};

  void Wait() {
    std::unique_lock lock(mutex);
    ++waiting;
    changed.wait(lock, [this] { return open; });
  }
  void Open() {
    {
      std::lock_guard lock(mutex);
      open = true;
    }
    changed.notify_all();
  }
};

// A reading is ended between two chapters: the read under way is not interrupted, the end waits for it, no
// further chapter is asked, and the reading is not done: the next one asks from the beginning.
void TestAnEndBetweenTwoChapters() {
  Asks asks;
  Door door;
  std::atomic<bool> read_ended{false};
  ChapterLengthsAhead ahead([&](const std::string& path) {
    const ChapterLength length = asks(path);
    if (path == "/a/l3") {
      door.Wait();
      read_ended = true;
    }
    return length;
  });
  int owner = 0, other = 0;
  ahead.Begin(&owner, {{"/a/l1", "/a/l2", "/a/l3"}, {"/a/r1"}});
  Expect(Until([&] { return door.waiting.load() == 1; }), "the reading comes to its second chapter");
  ExpectPaths(asks.Asked(), {"/a/r1", "/a/l3"}, "which is the one before the last");
  // One reading at a time: nothing is begun while this one stands, for its owner or for another.
  ahead.Begin(&owner, {{"/b/1"}});
  ahead.Begin(&other, {{"/b/2"}});
  // Another owner's end is not this reading's, and returns at once.
  ahead.End(&other);
  Expect(ahead.Reading() && !ahead.Done(), "the reading stands, in a read");
  std::atomic<bool> end_returned{false};
  std::atomic<bool> read_ended_before_the_end_returned{false};
  std::thread ender([&] {
    ahead.End(&owner);
    read_ended_before_the_end_returned = read_ended.load();
    end_returned = true;
  });
  // The reading no longer stands once its end has asked it to stop; the end itself is still waiting.
  Expect(Until([&] { return !ahead.Reading(); }), "the end takes the reading");
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  Expect(!end_returned.load(), "the end waits while the thread is in its read");
  door.Open();
  ender.join();
  Expect(read_ended_before_the_end_returned.load(), "the end returns when the read under way has ended");
  ExpectPaths(asks.Asked(), {"/a/r1", "/a/l3"}, "no chapter is asked behind the end");
  Expect(!ahead.Done(), "a reading ended before its last chapter is not done");
  // The next reading asks every chapter again: what the first one asked is remembered where it is asked.
  ahead.Begin(&other, {{"/a/l1", "/a/l2", "/a/l3"}, {"/a/r1"}});
  Expect(ahead.Reading() && Until([&] { return ahead.Done(); }), "a reading is begun again and runs to its end");
  ExpectPaths(
      asks.Asked(),
      {"/a/r1", "/a/l3", "/a/r1", "/a/l3", "/a/l2", "/a/l1"},
      "the next reading asks from its beginning, to its end");
  ahead.End(&other);
}

// A reading begun while an ended one's thread is still in its last read: each thread has its own stop, so
// the ended one asks nothing more when its read ends, and the new one runs to its end.
void TestAReadingBegunBehindAnEnd() {
  Asks asks;
  Door door;
  ChapterLengthsAhead ahead([&](const std::string& path) {
    const ChapterLength length = asks(path);
    if (path == "/a/l2")
      door.Wait();
    return length;
  });
  int owner = 0, other = 0;
  ahead.Begin(&owner, {{"/a/l1", "/a/l2"}});
  Expect(Until([&] { return door.waiting.load() == 1; }), "the first reading is in its first ask");
  std::thread ender([&] { ahead.End(&owner); });
  Expect(Until([&] { return !ahead.Reading(); }), "its end takes it");
  ahead.Begin(&other, {{"/b/1", "/b/2"}});
  Expect(ahead.Reading() && Until([&] { return ahead.Done(); }), "the second reading runs to its end beside it");
  ExpectPaths(asks.Asked(), {"/a/l2", "/b/2", "/b/1"}, "the second reading's chapters, behind the first's one");
  door.Open();
  ender.join();
  ExpectPaths(asks.Asked(), {"/a/l2", "/b/2", "/b/1"}, "the ended reading asks nothing when its read ends");
  ahead.End(&other);
}

// An object that goes while its thread is in a read asks the thread to stop and waits for it.
void TestAnObjectThatGoes() {
  Asks asks;
  Door door;
  std::chrono::steady_clock::time_point opened, gone;
  std::thread opener;
  {
    ChapterLengthsAhead ahead([&](const std::string& path) {
      const ChapterLength length = asks(path);
      if (path == "/a/l2")
        door.Wait();
      return length;
    });
    int owner = 0;
    ahead.Begin(&owner, {{"/a/l1", "/a/l2"}});
    Expect(Until([&] { return door.waiting.load() == 1; }), "the reading is in its first ask");
    opener = std::thread([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      opened = std::chrono::steady_clock::now();
      door.Open();
    });
  }
  gone = std::chrono::steady_clock::now();
  opener.join();
  Expect(gone >= opened, "the object goes only when its thread's read has ended");
  ExpectPaths(asks.Asked(), {"/a/l2"}, "and its thread asks no further chapter");
}

// A look that finds every path a regular file, the same one each time.
int LooksLikeAFile(const char*, struct stat* file) {
  *file = {};
  file->st_mode = S_IFREG | 0644;
  file->st_ino = 7;
  file->st_size = 4096;
  return 0;
}

// The thread and another asker at once, over one ChapterLengths, which holds no lock across a read. The
// thread asks from the last chapter and the other asker, as the application does, from the first: while
// the thread is in its read of the last, the other asker reads the first and has its answer; it then asks
// the last too, reads it itself and has that answer, still while the thread is in its own read, as it
// would have had with no thread. What either read is remembered for every ask after it.
void TestTwoAskersAtOnce() {
  Door door;
  std::atomic<int> reads{0};
  hm::application::ChapterLengths lengths(
      [&](const std::string& path) {
        // The first read is the reading's thread's, and stands at the door.
        if (++reads == 1)
          door.Wait();
        return path == "/a/l1" ? ChapterLength{25.0, 1500} : ChapterLength{50.0, 3000};
      },
      LooksLikeAFile);
  ChapterLengthsAhead ahead([&](const std::string& path) { return lengths.Of(path); });
  int owner = 0;
  ahead.Begin(&owner, {{"/a/l1", "/a/l2"}, {"/a/r1"}});
  Expect(Until([&] { return door.waiting.load() == 1; }), "the thread is in its read of the last chapter");
  const ChapterLength first = lengths.Of("/a/l1");
  Expect(
      first.fps == 25.0 && first.frame_count == 1500 && lengths.Reads() == 2,
      "another asker reads the first chapter and has its answer");
  const ChapterLength last = lengths.Of("/a/r1");
  Expect(
      last.fps == 50.0 && last.frame_count == 3000 && lengths.Reads() == 3,
      "and reads the last chapter itself, which the thread is in, and has that answer");
  Expect(!ahead.Done() && door.waiting.load() == 1, "while the thread is still in its read");
  door.Open();
  Expect(Until([&] { return ahead.Done(); }), "the thread's reading runs to its end");
  Expect(lengths.Reads() == 4, "the thread read the one chapter nobody had, and not the first again");
  lengths.Of("/a/l1");
  lengths.Of("/a/l2");
  lengths.Of("/a/r1");
  Expect(lengths.Reads() == 4, "an ask behind the reading finds every chapter remembered");
  ahead.End(&owner);
}

// The process's own: one object, with nothing begun.
void TestTheProcessOwn() {
  ChapterLengthsAhead& ahead = ChapterLengthsAhead::OfTheProcess();
  Expect(&ahead == &ChapterLengthsAhead::OfTheProcess(), "the process has one");
  Expect(!ahead.Reading() && !ahead.Done(), "which reads nothing before a source is made");
  int owner = 0;
  ahead.End(&owner);
  ahead.Begin(&owner, {{}, {}});
  Expect(!ahead.Reading() && !ahead.Done(), "and begins nothing for sources without a path");
  Expect(hm::application::RecordedChapterReads() == 0, "no chapter was opened");
}

// The process's own where its process ends with a reading standing, as a launch does that a builder behind
// the sources turns down: nothing releases the bin then. The object is one of the process's statics: where
// they are destroyed it asks its thread to stop and waits for the read under way, so the thread is in no
// read while what the process made before it goes. Here the chapter is a pipe that nobody writes to, which
// the reader cannot open until it has a writer. A copy of this process begins a reading of it, says that
// its thread is in the read, and ends as a process does: it is still there half a second later, and ends
// by 0 once the pipe has been given its writers, one for each of the reader's tries, none of which writes.
void TestTheProcessEnd() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string directory = std::string(root && *root ? root : "/tmp") + "/chapter-lengths-ahead-XXXXXX";
  const bool made = mkdtemp(directory.data()) != nullptr;
  const std::string chapter = directory + "/chapter.mp4";
  int said[2] = {-1, -1};
  Expect(made && mkfifo(chapter.c_str(), 0600) == 0 && pipe(said) == 0, "a pipe that nobody writes to");
  if (said[0] < 0)
    return;
  std::cout.flush();
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    // The copy: it ends with this test if this test is ended, the reader's own line for a chapter it
    // cannot open goes nowhere, and a byte written to a test that has given up waiting is no signal, so
    // that the test's own line tells what failed.
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    std::signal(SIGPIPE, SIG_IGN);
    close(said[0]);
    const int nowhere = open("/dev/null", O_WRONLY);
    if (nowhere >= 0)
      dup2(nowhere, STDERR_FILENO);
    // The reader is kept to its first backend. Behind FFmpeg, which the pipe turns away, OpenCV would go
    // on to its others: GStreamer, with the caller's registry and its plugin scanner, and the camera
    // backends, which look at the USB bus. The switches are OpenCV's own, read at a process's first open.
    for (const char* backend : {"GSTREAMER", "GPHOTO2", "FIREWIRE", "V4L2", "CV_IMAGES", "CV_MJPEG"})
      setenv((std::string("OPENCV_VIDEOIO_PRIORITY_") + backend).c_str(), "0", 1);
    static int owner = 0;
    ChapterLengthsAhead::OfTheProcess().Begin(&owner, {{chapter}});
    const char in_its_read = Until([] { return hm::application::RecordedChapterReads() == 1; }) ? 'r' : 'n';
    const ssize_t written = write(said[1], &in_its_read, 1);
    (void)written;
    // The thread comes to the pipe's open, and the process ends: its statics are destroyed.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::exit(0);
  }
  close(said[1]);
  Expect(child > 0, "a copy of the process");
  if (child <= 0) {
    close(said[0]);
    return;
  }
  char in_its_read = 0;
  pollfd reads{said[0], POLLIN, 0};
  const bool told = poll(&reads, 1, 60000) == 1 && read(said[0], &in_its_read, 1) == 1;
  close(said[0]);
  Expect(told && in_its_read == 'r', "the copy's thread is in its read of the pipe");
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  int status = 0;
  bool ended = waitpid(child, &status, WNOHANG) == child;
  Expect(!ended, "a process that ends with its thread in a read waits for the read");
  const auto bound = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  while (!ended && std::chrono::steady_clock::now() < bound) {
    // A writer for whoever waits in the pipe's open; it writes nothing, so the read ends with no length.
    const int writer = open(chapter.c_str(), O_WRONLY | O_NONBLOCK);
    if (writer >= 0)
      close(writer);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ended = waitpid(child, &status, WNOHANG) == child;
  }
  if (!ended) {
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
  }
  Expect(
      ended && WIFEXITED(status) && WEXITSTATUS(status) == 0,
      "and ends by 0 once the read has ended: status " + std::to_string(status));
  unlink(chapter.c_str());
  rmdir(directory.c_str());
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " <PipelineApp.cpp>" << std::endl;
    return 2;
  }
  TestThePaths();
  TestTheApplicationsText(argv[1]);
  TestAReading();
  TestNothingToAsk();
  TestAChapterWithoutALength();
  TestAnEndBetweenTwoChapters();
  TestAReadingBegunBehindAnEnd();
  TestAnObjectThatGoes();
  TestTwoAskersAtOnce();
  TestTheProcessOwn();
  TestTheProcessEnd();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
