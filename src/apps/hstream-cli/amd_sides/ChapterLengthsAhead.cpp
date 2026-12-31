// The lengths of a recording's chapters, asked ahead of the application (ChapterLengthsAhead.h).
// docs/gpu-backend-one-application-plan.md, unit 24b.
#include "src/apps/hstream-cli/amd_sides/ChapterLengthsAhead.h"

#include <cctype>
#include <utility>

#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/RunAhead.h"

namespace hm::application::amd {
namespace {

// An entry of a source's list as the application takes it (PipelineApp.cpp, split_uri_list): without the
// blanks at its two ends, by the C library's own reading of a blank.
std::string WithoutBlanks(absl::string_view item) {
  const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
  while (!item.empty() && blank(item.front()))
    item.remove_prefix(1);
  while (!item.empty() && blank(item.back()))
    item.remove_suffix(1);
  return std::string(item);
}

} // namespace

std::vector<std::string> ChapterPathsAsAsked(const NvDsSourceConfig& source) {
  std::vector<std::string> paths;
  // The sources the playback horizon asks (PipelineApp.cpp, playback_horizon_ns).
  if (!source.enable || (source.type != NV_DS_SOURCE_URI && source.type != NV_DS_SOURCE_URI_MULTIPLE))
    return paths;
  // A source's entries (duration_for_source_ns over split_uri_list): the list's, or the one `uri`.
  std::vector<std::string> entries;
  if (source.uri_list && *source.uri_list) {
    for (absl::string_view item : absl::StrSplit(source.uri_list, ';', absl::SkipEmpty())) {
      std::string entry = WithoutBlanks(item);
      if (!entry.empty())
        entries.push_back(std::move(entry));
    }
  }
  if (entries.empty() && source.uri && *source.uri)
    entries.emplace_back(source.uri);
  // An entry's path (file_uri_to_path). The sum ends at an entry that has none.
  for (const std::string& entry : entries) {
    if (!g_str_has_prefix(entry.c_str(), "file://"))
      break;
    gchar* file = g_filename_from_uri(entry.c_str(), nullptr, nullptr);
    if (!file)
      break;
    paths.emplace_back(file);
    g_free(file);
  }
  return paths;
}

std::vector<std::vector<std::string>> ChapterPathsAsAsked(guint count, const NvDsSourceConfig* sources) {
  std::vector<std::vector<std::string>> asked;
  for (guint source = 0; sources && source < count; ++source)
    asked.push_back(ChapterPathsAsAsked(sources[source]));
  return asked;
}

ChapterLengthsAhead::ChapterLengthsAhead(Ask ask) : ask_(std::move(ask)) {}

ChapterLengthsAhead::~ChapterLengthsAhead() {
  if (stop_)
    stop_->store(true);
  // The future goes here, while every member its thread reads is still there: it waits for the thread.
  reading_ = std::future<void>();
}

void ChapterLengthsAhead::Begin(const void* owner, std::vector<std::vector<std::string>> sources) {
  bool any = false;
  for (const auto& source : sources)
    any = any || !source.empty();
  std::lock_guard lock(mutex_);
  if (!any || done_.load() || reading_.valid())
    return;
  owner_ = owner;
  stop_ = std::make_shared<std::atomic<bool>>(false);
  // The thread has the word that stops it for itself: a reading that is begun while an ended one's thread
  // is still in its last read does not take that thread's stop away.
  reading_ = hm::RunAhead([this, stop = stop_, sources = std::move(sources)] { Read(sources, *stop); });
}

void ChapterLengthsAhead::End(const void* owner) {
  std::future<void> ended;
  {
    std::lock_guard lock(mutex_);
    if (!reading_.valid() || owner_ != owner)
      return;
    stop_->store(true);
    stop_.reset();
    owner_ = nullptr;
    ended = std::move(reading_);
  }
  // The future goes here, with no lock held: where its thread is in a read, this waits for that read.
}

bool ChapterLengthsAhead::Reading() const {
  std::lock_guard lock(mutex_);
  return reading_.valid();
}

bool ChapterLengthsAhead::Done() const {
  return done_.load();
}

ChapterLengthsAhead& ChapterLengthsAhead::OfTheProcess() {
  static ChapterLengthsAhead ahead([](const std::string& path) { return RecordedChapterLength(path); });
  return ahead;
}

// On the reading's own thread: from the last chapter to the first, where the application asks from the
// first to the last.
void ChapterLengthsAhead::Read(const std::vector<std::vector<std::string>>& sources, const std::atomic<bool>& stop) {
  for (auto source = sources.rbegin(); source != sources.rend(); ++source) {
    for (auto path = source->rbegin(); path != source->rend(); ++path) {
      if (stop.load())
        return;
      ask_(*path);
    }
  }
  done_.store(true);
}

} // namespace hm::application::amd
