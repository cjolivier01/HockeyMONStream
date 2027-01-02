#include "src/apps/hstream-ui/ShiftVideosModel.h"

#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <utility>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::ui::shift_videos {
namespace {
namespace fs = std::filesystem;
using shifts::FormatTime;

template <class Number>
std::string N(Number number) {
  return std::to_string(number);
}

// The sentence with each `{}` replaced by the next value.
std::string Filled(std::string_view sentence, std::initializer_list<std::string> values) {
  std::string text;
  auto value = values.begin();
  for (size_t at = 0; at < sentence.size();) {
    if (value != values.end() && sentence.compare(at, 2, "{}") == 0) {
      text += *value++;
      at += 2;
    } else {
      text += sentence[at++];
    }
  }
  return text;
}

std::string Joined(const std::vector<std::string>& parts, const char* between = ", ") {
  std::string text;
  for (const std::string& part : parts)
    text += (text.empty() ? "" : between) + part;
  return text;
}

// A share from 0 to 1 as a list's confidence is written: 0.87.
std::string ConfidenceText(double confidence) {
  char text[16];
  std::snprintf(text, sizeof(text), "%.2f", confidence);
  return text;
}

// A percentage with one decimal: 4.2.
std::string PercentText(double percent) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.1f", percent);
  return text;
}

// A file's size; 0 for what is no file.
uint64_t FileBytes(const fs::path& file) {
  struct stat status {};
  return ::stat(file.c_str(), &status) == 0 && S_ISREG(status.st_mode) ? static_cast<uint64_t>(status.st_size) : 0;
}

bool IsDirectory(const fs::path& path) {
  struct stat status {};
  return ::stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}

std::string SideWord(const std::string& side) {
  if (side == "home")
    return Sentence("side.home", "Home");
  if (side == "away")
    return Sentence("side.away", "Away");
  return Sentence("side.either", "Either side");
}

// A kind of archive as a sentence names it. A kind this build has no word for is named as the settings do.
std::string KindWords(const std::string& kind) {
  if (kind == "program_4k")
    return Sentence("archive.kind.program_4k", "4K Program copy");
  if (kind == "program")
    return Sentence("archive.kind.program", "Program archive");
  if (kind == "program_mobile")
    return Sentence("archive.kind.program_mobile", "mobile Program copy");
  if (kind == "stitched")
    return Sentence("archive.kind.stitched", "stitched panorama");
  return kind;
}

// The kinds of archive a scan reads, as words: "4K Program copy or Program archive".
std::string ScanKinds(const Snapshot& snapshot) {
  std::string text;
  for (size_t i = 0; i < snapshot.scan_routes.size(); ++i) {
    const std::string kind = KindWords(snapshot.scan_routes[i]);
    text = i == 0                             ? kind
        : i + 1 < snapshot.scan_routes.size() ? Sentence("join.and", "{}, {}", {text, kind})
                                              : Sentence("join.or", "{} or {}", {text, kind});
  }
  return text;
}

// A run as a sentence names it: by its number, which is what Recording shows, and its label where it has one.
std::string RunWords(const shifts::ListName& run) {
  if (run.label.empty())
    return Sentence("run", "recording version {}", {N(run.run)});
  return Sentence("run.labelled", "recording version {} ({})", {N(run.run), run.label});
}

// What an imported list was imported from, by its format.
std::string ImportedFrom(const std::string& format) {
  if (format == "table")
    return Sentence("import.table", "a table");
  if (format == "times")
    return Sentence("import.times", "a player's times");
  if (format == "rows")
    return Sentence("import.rows", "a file of shift rows");
  return Sentence("import.list", "a detector's list");
}

std::string StateWord(shifts::ShiftState state) {
  switch (state) {
    case shifts::ShiftState::kDetected:
      return Sentence("shifts.state.detected", "detected");
    case shifts::ShiftState::kImported:
      return Sentence("shifts.state.imported", "imported");
    case shifts::ShiftState::kAdded:
      return Sentence("shifts.state.added", "added");
    case shifts::ShiftState::kConfirmed:
      return Sentence("shifts.state.confirmed", "confirmed");
    case shifts::ShiftState::kEdited:
      return Sentence("shifts.state.edited", "edited");
    case shifts::ShiftState::kDropped:
      break;
  }
  return Sentence("shifts.state.dropped", "dropped");
}

// Whether a player's video holds a shift, and why not where it does not.
std::string InVideoWords(shifts::LeftOut why) {
  switch (why) {
    case shifts::LeftOut::kDropped:
      return Sentence("shifts.in_video.dropped", "no: dropped");
    case shifts::LeftOut::kNoRead:
      return Sentence("shifts.in_video.no_read", "no: no read of the number");
    case shifts::LeftOut::kUnsure:
      return Sentence("shifts.in_video.unsure", "no: less sure than a video takes");
    case shifts::LeftOut::kInVideo:
      break;
  }
  return Sentence("shifts.in_video.yes", "yes");
}

// What is said of a video: one of the library's four answers, and a fifth word while the read is still
// checking the videos.
std::string VideoWord(const std::optional<shifts::VideoState>& state) {
  if (!state)
    return Sentence("video.checking", "checking");
  switch (*state) {
    case shifts::VideoState::kCurrent:
      return Sentence("video.current", "current");
    case shifts::VideoState::kOutOfDate:
      return Sentence("video.out_of_date", "out of date");
    case shifts::VideoState::kNotChecked:
      return Sentence("video.not_checked", "not checked");
    case shifts::VideoState::kNone:
      break;
  }
  return Sentence("video.none", "none");
}

// What the For review column says of a row a person is shown to look at.
std::string ForReviewWord() {
  return Sentence("shifts.for_review", "yes");
}

const VideoFacts& FactsOf(const Snapshot& snapshot, const std::string& file_name) {
  static const VideoFacts none;
  const auto found = snapshot.video_facts.find(file_name);
  return found == snapshot.video_facts.end() ? none : found->second;
}

// Whether the game has a roster that lists somebody.
bool HasRoster(const Snapshot& snapshot) {
  return !snapshot.roster.sha256.empty() &&
      (!snapshot.roster.roster.home.empty() || !snapshot.roster.roster.away.empty());
}

// Whether the list that is shown is the detection of the run in view.
bool ShowsRunsDetection(const Snapshot& snapshot) {
  return snapshot.shown && snapshot.run && snapshot.shown->chosen.name == snapshot.run->name;
}

shifts::ListChecks ChecksOf(const Snapshot& snapshot) {
  return shifts::CheckList(
      snapshot.shown->list,
      snapshot.shown->effective,
      snapshot.roster.sha256.empty() ? nullptr : &snapshot.roster.roster,
      snapshot.settings.video,
      snapshot.settings.review);
}

// A meta row of the evidence in view; empty where it has none.
std::string Meta(const Snapshot& snapshot, const char* key) {
  if (!snapshot.evidence)
    return {};
  const auto found = snapshot.evidence->find(key);
  return found == snapshot.evidence->end() ? std::string() : found->second;
}

// Everything of a read but whether the videos are current. False where the read was stopped.
bool ReadDocuments(Snapshot* snapshot, const std::function<bool()>& stopped) {
  const fs::path& game = snapshot->game;
  const Choice& choice = snapshot->asked;
  const auto unreadable = [&](const std::string& why) {
    snapshot->fault = why;
    snapshot->log.push_back(why);
    return true;
  };

  // The settings: the bundled baseline alone, as the command-line tool reads them.
  const auto baseline = baseline_config::load();
  if (!baseline.ok())
    return unreadable(std::string(baseline.status().message()));
  const auto settings = shifts::ReadShiftSettings(*baseline, false);
  if (!settings.ok())
    return unreadable(std::string(settings.status().message()));
  snapshot->settings = *settings;
  const auto scan = shifts::ResolveScanSettings(baseline->values);
  if (!scan.ok())
    return unreadable(Sentence(
        "log.baseline", "{} (the baseline is {})", {std::string(scan.status().message()), baseline->path.string()}));
  snapshot->scan_routes = scan->routes;
  snapshot->scan_warn_below_looks_per_second = scan->warn_below_looks_per_second;
  const auto id = shifts::GameIdOf(game, std::nullopt);
  if (!id.ok())
    return unreadable(std::string(id.status().message()));
  snapshot->game_id = *id;
  if (stopped())
    return false;

  // The recordings, each with the archives of its run that a scan reads: the database's label and number, a
  // kind of `shifts.scan.routes`, in that order.
  snapshot->archives = recording::DiscoverPublishedArchives(game, snapshot->game_id);
  std::vector<recording::PublishedRecording> published =
      recording::DiscoverPublishedRecordings(game, snapshot->game_id);
  for (const recording::PublishedRecording& row : published) {
    Recording recording;
    recording.published = row;
    recording.database_name = fs::path(row.database_path).filename().string();
    recording.run = shifts::ListNameForDatabase(recording.database_name);
    if (recording.run)
      for (const std::string& route : snapshot->scan_routes)
        for (const recording::PublishedArchive& archive : snapshot->archives)
          if (archive.kind == route && archive.label == recording.run->label &&
              archive.generation == recording.run->run)
            recording.scan_archives.push_back(archive.name);
    snapshot->recordings.push_back(std::move(recording));
  }
  if (stopped())
    return false;
  snapshot->lists = shifts::Lists(game);
  const auto has_list = [&](const std::string& name) {
    return std::any_of(snapshot->lists.begin(), snapshot->lists.end(), [&](const shifts::ListName& list) {
      return list.name == name;
    });
  };

  // The recording a person chose, where the game still has it.
  int chosen_recording = -1;
  if (!choice.database.empty())
    for (size_t i = 0; i < snapshot->recordings.size() && chosen_recording < 0; ++i)
      if (snapshot->recordings[i].database_name == choice.database &&
          (choice.run_id.empty() || snapshot->recordings[i].published.run_id == choice.run_id))
        chosen_recording = static_cast<int>(i);

  // Which list is shown: the one a person chose; else the detection of the recording he chose; else the
  // game's choice, which is the tool's without a name and without a run.
  std::string list_name;
  if (!choice.list.empty() && has_list(choice.list)) {
    list_name = choice.list;
  } else if (chosen_recording >= 0) {
    const std::optional<shifts::ListName>& run = snapshot->recordings[chosen_recording].run;
    if (run && has_list(run->name))
      list_name = run->name;
  } else {
    const auto game_choice = shifts::ChooseAmong(snapshot->lists, std::string(), std::nullopt);
    if (game_choice.ok())
      list_name = game_choice->name;
    else if (!absl::IsNotFound(game_choice.status()))
      snapshot->log.push_back(std::string(game_choice.status().message()));
  }
  const std::optional<shifts::ListName> list = list_name.empty() ? std::nullopt : shifts::ParseListName(list_name);

  // Which recording is in view: the one a person chose; else the run the list was detected in, where its
  // database is still in the game; else, without a detected list, the game's newest unplanned recording, or
  // its newest where every one is planned.
  if (chosen_recording >= 0) {
    snapshot->recording = chosen_recording;
  } else if (list && !list->imported) {
    for (size_t i = 0; i < snapshot->recordings.size() && snapshot->recording < 0; ++i)
      if (snapshot->recordings[i].run && snapshot->recordings[i].run->name == list->name)
        snapshot->recording = static_cast<int>(i);
  } else if (!snapshot->recordings.empty()) {
    snapshot->recording = 0;
    if (const auto latest = recording::LatestUnplanned(published))
      for (size_t i = 0; i < snapshot->recordings.size(); ++i)
        if (snapshot->recordings[i].published.database_path == latest->database_path &&
            snapshot->recordings[i].published.run_id == latest->run_id) {
          snapshot->recording = static_cast<int>(i);
          break;
        }
  }
  if (snapshot->recording >= 0)
    snapshot->run = snapshot->recordings[snapshot->recording].run;
  else if (list && !list->imported)
    snapshot->run = list;
  if (stopped())
    return false;

  // The evidence of the run in view. With no run in view, the game's only evidence says which run it is of.
  if (snapshot->run || snapshot->recording < 0) {
    const auto found =
        shifts::FindGameEvidence(game, snapshot->run ? std::optional<int64_t>(snapshot->run->run) : std::nullopt);
    if (!found.ok()) {
      if (!absl::IsNotFound(found.status()))
        snapshot->log.push_back(std::string(found.status().message()));
    } else if (!snapshot->run || found->list_name == snapshot->run->name) {
      if (!snapshot->run)
        snapshot->run = shifts::ParseListName(found->list_name);
      snapshot->evidence_name = found->name;
      auto meta = shifts::ReadEvidenceMeta(found->file);
      if (meta.ok())
        snapshot->evidence = std::move(*meta);
      else
        snapshot->log.push_back(std::string(meta.status().message()));
    }
  }
  if (stopped())
    return false;

  auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  if (roster.ok())
    snapshot->roster = std::move(*roster);
  else
    snapshot->log.push_back(std::string(roster.status().message()));

  if (!list_name.empty()) {
    snapshot->list_name = list_name;
    auto shown = shifts::OpenShownList(game, list_name, std::nullopt, snapshot->settings.correct);
    if (shown.ok()) {
      for (const std::string& note : shown->notes)
        snapshot->log.push_back(note);
      snapshot->shown = std::move(*shown);
    } else {
      snapshot->list_fault = std::string(shown.status().message());
      snapshot->log.push_back(snapshot->list_fault);
    }
  }
  if (stopped())
    return false;

  // The videos, each with the size of its file. A sidecar whose video is gone has none.
  snapshot->video_folder = IsDirectory(game / shifts::kVideoDirectory);
  snapshot->videos = shifts::ListVideos(game);
  for (const shifts::PublishedVideo& video : snapshot->videos.videos)
    snapshot->video_facts[video.file_name].bytes =
        video.present ? FileBytes(game / shifts::kVideoDirectory / video.file_name) : 0;
  for (const std::string& unread : snapshot->videos.unread)
    snapshot->log.push_back(
        Sentence("log.sidecar_unread", "{} does not read as a video's sidecar and is passed over.", {unread}));
  if (snapshot->videos.more)
    snapshot->log.push_back(Sentence(
        "log.sidecars_more",
        "The game's video folder holds more videos than the {} that are read.",
        {N(shifts::kMaximumListedVideos)}));
  return true;
}
} // namespace

std::string Sentence(const char* /*key*/, std::string_view sentence, std::initializer_list<std::string> values) {
  return Filled(sentence, values);
}

std::string CountedSentence(
    const char* /*key*/,
    std::string_view one,
    std::string_view many,
    size_t count,
    std::initializer_list<std::string> values) {
  return Filled(count == 1 ? one : many, values);
}

std::string SizeText(uint64_t bytes) {
  if (bytes < 1000)
    return Sentence("size.bytes", "{} B", {N(bytes)});
  // The largest unit in which the size is at least one; 999.95 of a unit and more rounds to a thousand of
  // it, which is written as one of the next.
  double value = static_cast<double>(bytes) / 1000;
  int unit = 0;
  while (unit < 3 && value >= 999.95) {
    value /= 1000;
    ++unit;
  }
  char number[32];
  std::snprintf(number, sizeof(number), "%.1f", value);
  switch (unit) {
    case 0:
      return Sentence("size.kilobytes", "{} kB", {number});
    case 1:
      return Sentence("size.megabytes", "{} MB", {number});
    case 2:
      return Sentence("size.gigabytes", "{} GB", {number});
    default:
      break;
  }
  return Sentence("size.terabytes", "{} TB", {number});
}

void ReadGame(
    const std::filesystem::path& game,
    const Choice& choice,
    const Deliver& deliver,
    const std::function<bool()>& cancelled) {
  const auto stopped = [&] { return cancelled && cancelled(); };
  auto first = std::make_shared<Snapshot>();
  first->game = game;
  first->asked = choice;
  try {
    if (!ReadDocuments(first.get(), stopped))
      return;
  } catch (const std::exception& error) {
    first->fault = error.what();
    first->log.push_back(first->fault);
  }
  if (first->fault.empty())
    first->log.push_back(
        first->shown ? Sentence("log.shown", "Read {}: showing {}.", {first->game_id, first->list_name})
                     : Sentence("log.no_list", "Read {}: no list is shown.", {first->game_id}));
  // The second delivery is made from a copy that is taken before the first is handed over: what was handed
  // over is the interface's, and this thread does not look at it again.
  auto second = std::make_shared<Snapshot>(*first);
  second->log.clear();
  if (stopped())
    return;
  deliver(first);

  // Whether each video is the one a cut would write now, against the list that is shown. Each archive the
  // videos were cut from is opened once; an archive that does not open leaves its videos unchecked and says
  // why in one line, and those videos are not counted among the checked.
  size_t checked = 0;
  if (second->shown) {
    try {
      shifts::VideoStates states(game, second->list_name, second->settings);
      for (const shifts::PublishedVideo& video : second->videos.videos) {
        if (stopped())
          return;
        if (!video.present)
          continue;
        const shifts::VideoState state = states.StateOf(&video, second->shown->effective);
        second->video_facts[video.file_name].state = state;
        checked += state != shifts::VideoState::kNotChecked;
      }
      for (const std::string& unchecked : states.unchecked())
        second->log.push_back(unchecked);
    } catch (const std::exception& error) {
      second->log.push_back(error.what());
    }
  }
  if (checked > 0)
    second->log.push_back(CountedSentence(
        "log.videos_checked",
        "Checked whether {} video is the one a cut would write now.",
        "Checked whether {} videos are the ones a cut would write now.",
        checked,
        {N(checked)}));
  second->videos_checked = true;
  if (stopped())
    return;
  deliver(second);
}

StateLine StateOf(const Snapshot& snapshot) {
  StateLine line;
  if (!snapshot.fault.empty()) {
    line.state = GameState::kUnreadable;
    line.text = Sentence("state.unreadable", "This game's shifts cannot be shown. The log says why.");
    return line;
  }
  // Said after any other state where the game has lists and none is shown.
  const auto with_lists = [&](std::string text) {
    if (!snapshot.lists.empty())
      text += " " +
          CountedSentence(
                  "state.choose",
                  "The game has {} list: choose it under Shifts from.",
                  "The game has {} lists: choose one under Shifts from.",
                  snapshot.lists.size(),
                  {N(snapshot.lists.size())});
    return text;
  };

  if (snapshot.shown) {
    const shifts::ShiftList& list = snapshot.shown->list;
    line.state = GameState::kList;
    if (list.source.kind == "imported") {
      line.text = Sentence(
          "state.list.imported",
          "{} holds shifts imported from {}, made {}.",
          {snapshot.list_name, ImportedFrom(list.source.format), list.created_utc});
    } else {
      line.text = Sentence(
          "state.list.detected",
          "{} holds the shifts detected in {}, made {}.",
          {snapshot.list_name, RunWords(snapshot.shown->chosen), list.created_utc});
      // Whether a solve would give this list again, as far as the list records what it was made with.
      if (ChecksOf(snapshot).roster_changed) {
        line.age = ListAge::kOld;
        line.text += " " +
            Sentence("state.list.old.roster",
                     "The roster's numbers have changed since: working the shifts out again would give "
                     "another list.");
      } else if (
          !snapshot.roster.sha256.empty() && list.source.generator && !list.source.generator->roster_sha256.empty()) {
        line.age = ListAge::kCurrent;
        line.text += " " + Sentence("state.list.current", "It was made with the roster as it is now.");
      }
    }
    size_t applied = 0;
    for (const shifts::StatementEffect effect : snapshot.shown->effective.statements)
      applied += effect != shifts::StatementEffect::kUndone;
    if (applied > 0)
      line.text += " " +
          CountedSentence(
                       "state.list.statements",
                       "{} statement of a person applies to it.",
                       "{} statements of a person apply to it.",
                       applied,
                       {N(applied)});
    return line;
  }
  if (!snapshot.list_name.empty()) {
    line.state = GameState::kUnreadable;
    line.text = Sentence("state.list.unreadable", "{} cannot be shown. The log says why.", {snapshot.list_name});
    return line;
  }

  // No list is shown: what the run in view lacks, in the order a game gains it.
  const Recording* recording =
      snapshot.recording >= 0 ? &snapshot.recordings[static_cast<size_t>(snapshot.recording)] : nullptr;
  if (!snapshot.evidence_name.empty() && snapshot.run) {
    const std::string archive = Meta(snapshot, shifts::evidence_key::kArchiveName);
    const std::string scanned = archive.empty()
        ? Sentence("state.scanned", "Sweater numbers were read from {}.", {RunWords(*snapshot.run)})
        : Sentence(
              "state.scanned.archive", "Sweater numbers were read from {}, in {}.", {RunWords(*snapshot.run), archive});
    if (!HasRoster(snapshot)) {
      line.state = GameState::kNoRoster;
      line.text = with_lists(
          scanned + " " +
          Sentence(
              "state.no_roster",
              "The game has no roster yet: shifts are worked out once somebody says which numbers one side wore. The "
              "owner's own side is enough."));
    } else {
      line.state = GameState::kNoList;
      line.text = with_lists(
          scanned + " " +
          Sentence("state.no_list", "The game has a roster, and no shifts have been worked out from the two yet."));
    }
    return line;
  }
  if (recording && recording->run && !recording->scan_archives.empty()) {
    line.state = GameState::kNoEvidence;
    line.text = with_lists(Sentence(
        "state.no_evidence",
        "No sweater numbers have been read from {} yet: detecting its shifts begins with a scan of {}.",
        {RunWords(*recording->run), recording->scan_archives.front()}));
    return line;
  }
  line.state = GameState::kNoRun;
  if (recording && recording->run)
    line.text = with_lists(Sentence(
        "state.no_run.archive",
        "Shifts cannot be detected in {}: a detection reads the {} of the same run, and the game's folder holds "
        "none.",
        {RunWords(*recording->run), ScanKinds(snapshot)}));
  else
    line.text = with_lists(Sentence(
        "state.no_run.database",
        "This game has no recording that shifts can be detected in: a detection needs the telemetry database of a "
        "completed run. Play the game with DriveGPT database on."));
  return line;
}

std::vector<Item> ListItems(const Snapshot& snapshot) {
  std::vector<shifts::ListName> detected, imported;
  for (const shifts::ListName& list : snapshot.lists)
    (list.imported ? imported : detected).push_back(list);
  // The newest run first; two lists of one number by their names.
  std::stable_sort(detected.begin(), detected.end(), [](const shifts::ListName& left, const shifts::ListName& right) {
    return left.run > right.run;
  });
  std::vector<Item> items;
  for (const shifts::ListName& list : detected)
    items.push_back({Sentence("list.item.detected", "{}: detected in {}", {list.name, RunWords(list)}), list.name});
  for (const shifts::ListName& list : imported)
    items.push_back({Sentence("list.item.imported", "{}: imported", {list.name}), list.name});
  return items;
}

std::vector<Item> ArchiveItems(const Snapshot& snapshot) {
  std::vector<Item> items = {{Sentence("archive.item.automatic", "Automatic"), std::string()}};
  for (const recording::PublishedArchive& archive : snapshot.archives)
    items.push_back({Sentence("archive.item", "{} ({})", {archive.name, KindWords(archive.kind)}), archive.name});
  return items;
}

Choice WithRecording(Choice choice, const std::string& database, const std::string& run_id) {
  choice.database = database;
  choice.run_id = run_id;
  choice.list.clear();
  return choice;
}

Choice WithList(const Snapshot& snapshot, Choice choice, const std::string& list) {
  choice.list = list;
  const auto parsed = shifts::ParseListName(list);
  if (!parsed || parsed->imported) {
    // An import is of no run, and the recording stays. Where nobody picked one, the one in view is named:
    // left unnamed, the next read would work it out again without the detection that had put it in view,
    // and show the newest of the game's recordings that is not planned.
    if (choice.database.empty() && snapshot.recording >= 0) {
      const Recording& in_view = snapshot.recordings[static_cast<size_t>(snapshot.recording)];
      choice.database = in_view.database_name;
      choice.run_id = in_view.published.run_id;
    }
    return choice;
  }
  choice.database.clear();
  choice.run_id.clear();
  for (const Recording& recording : snapshot.recordings)
    if (recording.run && recording.run->name == parsed->name) {
      choice.database = recording.database_name;
      choice.run_id = recording.published.run_id;
      break;
    }
  return choice;
}

std::vector<std::string> PlayerHeads(const Snapshot& snapshot) {
  std::vector<std::string> heads(kPlayerColumns);
  heads[kPlayerSide] = Sentence("players.head.side", "Side");
  heads[kPlayerNumber] = Sentence("players.head.number", "Number");
  heads[kPlayerRole] = Sentence("players.head.role", "Role");
  heads[kPlayerShifts] = Sentence("players.head.shifts", "Shifts");
  // A stay holds the stoppages inside it; a list of clips holds what a video shows, as it stands.
  heads[kPlayerOnIce] = snapshot.shown && snapshot.shown->list.bounds != "stay"
      ? Sentence("players.head.clips", "Clips")
      : Sentence("players.head.on_ice", "On ice");
  heads[kPlayerInPlay] = Sentence("players.head.in_play", "In play");
  heads[kPlayerRead] = Sentence("players.head.read", "Read");
  heads[kPlayerInVideo] = Sentence("players.head.in_video", "In the video");
  heads[kPlayerLeftOut] = Sentence("players.head.left_out", "Left out");
  heads[kPlayerToReview] = Sentence("players.head.to_review", "To review");
  heads[kPlayerCandidates] = Sentence("players.head.candidates", "Candidates");
  heads[kPlayerVideo] = Sentence("players.head.video", "Video");
  return heads;
}

std::vector<PlayerRow> PlayerRows(const Snapshot& snapshot) {
  std::vector<PlayerRow> rows;
  if (!snapshot.shown)
    return rows;
  const shifts::ShiftList& list = snapshot.shown->list;
  const auto sweater = [&](const std::string& side) {
    const std::optional<shifts::TeamReport>& report = side == "away" ? list.away : list.home;
    return !side.empty() && report ? report->sweater_rgb : std::nullopt;
  };
  const auto of_player = [&](const shifts::EffectivePlayer& player) {
    PlayerRow row;
    row.player = {player.side, player.number};
    row.sweater = sweater(player.side);
    const shifts::PlayerSummary summary =
        shifts::Summarize(player, list, snapshot.settings.video, snapshot.settings.review);
    // Of the shifts a video leaves out, how many for each reason.
    size_t no_read = 0, unsure = 0;
    for (const shifts::EffectiveShift& shift : player.shifts) {
      const shifts::LeftOut why = shifts::WhyLeftOut(shift, snapshot.settings.video);
      no_read += why == shifts::LeftOut::kNoRead;
      unsure += why == shifts::LeftOut::kUnsure;
    }
    std::vector<std::string> left_out;
    if (no_read > 0)
      left_out.push_back(Sentence("players.left_out.no_read", "{} without a read", {N(no_read)}));
    if (unsure > 0)
      left_out.push_back(Sentence("players.left_out.unsure", "{} unsure", {N(unsure)}));
    if (summary.dropped > 0)
      left_out.push_back(Sentence("players.left_out.dropped", "{} dropped", {N(summary.dropped)}));

    row.cells.assign(kPlayerColumns, std::string());
    row.cells[kPlayerSide] = SideWord(player.side);
    row.cells[kPlayerNumber] = player.number;
    row.cells[kPlayerRole] =
        player.role == "goalie" ? Sentence("role.goalie", "goalie") : Sentence("role.skater", "skater");
    row.cells[kPlayerShifts] = N(summary.shifts);
    // A player without a shift has no time to show: a goalie, a player without a number.
    if (summary.shifts > 0) {
      row.cells[kPlayerOnIce] = FormatTime(summary.on_ice_ms);
      if (list.play)
        row.cells[kPlayerInPlay] = FormatTime(summary.in_play_ms);
    }
    // The share of his time in shifts a read of his number supports, rounded down: never 100% where a shift
    // has no read.
    if (summary.on_ice_ms > 0)
      row.cells[kPlayerRead] = Sentence("players.read", "{}%", {N(100 * summary.read_ms / summary.on_ice_ms)});
    row.cells[kPlayerInVideo] = N(summary.in_video);
    row.cells[kPlayerLeftOut] = Joined(left_out);
    row.cells[kPlayerToReview] = N(summary.to_review);
    row.cells[kPlayerCandidates] = N(summary.candidates);
    if (const shifts::PublishedVideo* video =
            shifts::NewestVideo(snapshot.videos.videos, player, snapshot.asked.archive)) {
      const VideoFacts& facts = FactsOf(snapshot, video->file_name);
      row.video_file = video->file_name;
      row.video_bytes = facts.bytes;
      row.cells[kPlayerVideo] =
          Sentence("players.video", "{}: {} ({})", {VideoWord(facts.state), video->file_name, SizeText(facts.bytes)});
    } else {
      row.cells[kPlayerVideo] = VideoWord(shifts::VideoState::kNone);
    }
    return row;
  };
  const auto of_unnamed = [&](const shifts::UnnamedTime& unnamed) {
    PlayerRow row;
    row.unnamed = true;
    row.player.side = unnamed.side;
    row.sweater = sweater(unnamed.side);
    row.cells.assign(kPlayerColumns, std::string());
    row.cells[kPlayerSide] = SideWord(unnamed.side);
    row.cells[kPlayerNumber] = Sentence("players.unnamed", "unnamed");
    row.cells[kPlayerShifts] = CountedSentence(
        "players.unnamed.stretches", "{} stretch", "{} stretches", unnamed.stretches, {N(unnamed.stretches)});
    row.cells[kPlayerOnIce] = FormatTime(unnamed.length_ms);
    if (const std::optional<double> percent = shifts::UnnamedPercentOfPlay(list, unnamed))
      row.cells[kPlayerInPlay] = Sentence("players.unnamed.of_play", "{}% of the play", {PercentText(*percent)});
    return row;
  };

  const std::vector<shifts::UnnamedTime> unnamed = shifts::UnnamedTimes(list);
  for (const char* side : {"home", "away"}) {
    for (const shifts::EffectivePlayer& player : snapshot.shown->effective.players)
      if (player.side == side)
        rows.push_back(of_player(player));
    for (const shifts::UnnamedTime& of_side : unnamed)
      if (of_side.side == side)
        rows.push_back(of_unnamed(of_side));
  }
  for (const shifts::UnnamedTime& of_side : unnamed)
    if (of_side.side.empty())
      rows.push_back(of_unnamed(of_side));
  return rows;
}

std::string TickedLine(const Snapshot& snapshot, const std::vector<shifts::PlayerKey>& ticked) {
  if (!snapshot.shown)
    return {};
  size_t players = 0, with_video = 0;
  uint64_t bytes = 0;
  for (const PlayerRow& row : PlayerRows(snapshot)) {
    if (row.unnamed)
      continue;
    const bool is_ticked = std::any_of(ticked.begin(), ticked.end(), [&](const shifts::PlayerKey& key) {
      return key.side == row.player.side && key.number == row.player.number;
    });
    if (!is_ticked)
      continue;
    ++players;
    if (!row.video_file.empty()) {
      ++with_video;
      bytes += row.video_bytes;
    }
  }
  if (players == 0)
    return Sentence("ticked.none", "No player is ticked.");
  if (with_video == 0)
    return CountedSentence(
        "ticked.no_video",
        "{} player is ticked; he has no video.",
        "{} players are ticked; none of them has a video.",
        players,
        {N(players)});
  return CountedSentence(
      "ticked",
      "{} player is ticked; his newest video is {}.",
      "{} players are ticked; their newest videos are {} in all.",
      players,
      {N(players), SizeText(bytes)});
}

std::vector<std::string> ShiftHeads() {
  std::vector<std::string> heads(kShiftColumns);
  heads[kShiftNumber] = Sentence("shifts.head.number", "Shift");
  heads[kShiftPeriod] = Sentence("shifts.head.period", "Period");
  heads[kShiftStart] = Sentence("shifts.head.start", "Start");
  heads[kShiftEnd] = Sentence("shifts.head.end", "End");
  heads[kShiftLength] = Sentence("shifts.head.length", "Length");
  heads[kShiftConfidence] = Sentence("shifts.head.confidence", "Confidence");
  heads[kShiftReads] = Sentence("shifts.head.reads", "Reads");
  heads[kShiftState] = Sentence("shifts.head.state", "State");
  heads[kShiftInVideo] = Sentence("shifts.head.in_video", "In the video");
  heads[kShiftForReview] = Sentence("shifts.head.for_review", "For review");
  return heads;
}

std::vector<ShiftRow> ShiftRows(const Snapshot& snapshot, const shifts::PlayerKey& key) {
  std::vector<ShiftRow> rows;
  if (!snapshot.shown)
    return rows;
  const shifts::ShiftList& list = snapshot.shown->list;
  const shifts::EffectivePlayer* player = shifts::FindPlayer(snapshot.shown->effective, key);
  if (!player)
    return rows;
  const shifts::ShownTimes times = shifts::TimesOf(list);
  // What a shift's row and a candidate's have alike: the period, where it begins and ends, and its length.
  const auto span = [&](int64_t start_ms, int64_t end_ms) {
    ShiftRow row;
    row.start_ms = start_ms;
    row.end_ms = end_ms;
    row.cells.assign(kShiftColumns, std::string());
    if (const shifts::Period* period = shifts::FirstPeriodOverlapped(list, start_ms, end_ms))
      row.cells[kShiftPeriod] = N(period->number);
    row.cells[kShiftStart] = FormatTime(start_ms - times.origin_ms);
    row.cells[kShiftEnd] = FormatTime(end_ms - times.origin_ms);
    row.cells[kShiftLength] = FormatTime(end_ms - start_ms);
    return row;
  };
  for (const shifts::EffectiveShift& shift : player->shifts) {
    ShiftRow row = span(shift.start_ms, shift.end_ms);
    row.number = shift.number;
    row.cells[kShiftNumber] = N(shift.number);
    row.cells[kShiftConfidence] = ConfidenceText(shift.confidence);
    row.cells[kShiftReads] = shift.inferred ? Sentence("shifts.reads.none", "no read")
        : shift.reads                       ? N(*shift.reads)
                                            : std::string();
    row.cells[kShiftState] = StateWord(shift.state);
    row.cells[kShiftInVideo] = InVideoWords(shifts::WhyLeftOut(shift, snapshot.settings.video));
    if (shifts::ForReview(shift, snapshot.settings.video, snapshot.settings.review))
      row.cells[kShiftForReview] = ForReviewWord();
    rows.push_back(std::move(row));
  }
  if (const shifts::Player* listed = shifts::ListedPlayer(list, *player))
    for (const shifts::NumberedCandidate& open : shifts::OpenCandidates(*listed, *player)) {
      const shifts::Candidate& candidate = *open.candidate;
      ShiftRow row = span(candidate.start_ms, candidate.end_ms);
      row.candidate = true;
      row.number = open.number;
      row.cells[kShiftNumber] = Sentence("shifts.candidate.number", "c{}", {N(open.number)});
      row.cells[kShiftConfidence] = ConfidenceText(candidate.confidence);
      if (candidate.reads)
        row.cells[kShiftReads] = N(*candidate.reads);
      // In a list that carries play: a candidate in an intermission or after the last whistle.
      const bool idle =
          list.play && shifts::PlayedMilliseconds({{candidate.start_ms, candidate.end_ms}}, *list.play) == 0;
      row.cells[kShiftState] = idle
          ? Sentence("shifts.state.candidate.idle", "candidate, shown by {} alone, no play in it", {candidate.decoder})
          : Sentence("shifts.state.candidate", "candidate, shown by {} alone", {candidate.decoder});
      row.cells[kShiftInVideo] = Sentence("shifts.in_video.candidate", "no: a candidate");
      // An open candidate is what a review file shows beside the shifts for review.
      row.cells[kShiftForReview] = ForReviewWord();
      rows.push_back(std::move(row));
    }
  return rows;
}

std::string TimesLine(const Snapshot& snapshot) {
  if (!snapshot.shown)
    return {};
  const shifts::ShiftList& list = snapshot.shown->list;
  // As `TimesOf` counts them: from the list's own archive where it names one.
  std::string text = list.clock.origin_ns && list.source.archive
      ? Sentence("times.archive", "Times are positions in {}.", {list.source.archive->name})
      : Sentence("times.game", "Times are game time.");
  if (!list.periods.empty())
    text += " " + Sentence("times.periods", "Periods are estimated from the play.");
  return text;
}

std::vector<VideoRow> VideosOf(const Snapshot& snapshot, const shifts::PlayerKey& player) {
  std::vector<VideoRow> rows;
  // The game's videos stand oldest first.
  for (auto video = snapshot.videos.videos.rbegin(); video != snapshot.videos.videos.rend(); ++video) {
    if (video->sidecar.side != player.side || video->sidecar.number != player.number)
      continue;
    const VideoFacts& facts = FactsOf(snapshot, video->file_name);
    const std::string form = video->sidecar.form == "review" ? Sentence("video.form.review", "review file")
                                                             : Sentence("video.form.copy", "video");
    rows.push_back(
        {video->file_name,
         video->present ? Sentence(
                              "video.row",
                              "{}: {}, {}, {}",
                              {video->file_name, form, SizeText(facts.bytes), VideoWord(facts.state)})
                        : Sentence("video.row.gone", "{}: {}, the file is gone", {video->file_name, form})});
  }
  return rows;
}

std::vector<CheckGroup> ChecksAndWarnings(const Snapshot& snapshot) {
  std::vector<CheckGroup> groups;
  const auto add = [&](std::string heading, std::vector<std::string> lines) {
    if (!lines.empty())
      groups.push_back({std::move(heading), std::move(lines)});
  };

  if (snapshot.shown) {
    const shifts::ShiftList& list = snapshot.shown->list;
    const shifts::ShownTimes times = shifts::TimesOf(list);
    const shifts::ListChecks checks = ChecksOf(snapshot);
    std::vector<std::string> lines;
    if (!checks.asserted_archive.empty())
      lines.push_back(Sentence(
          "check.asserted_archive",
          "The archive {} was taken for this recording's on a person's word, not by its name.",
          {checks.asserted_archive}));
    if (checks.roster_changed)
      lines.push_back(
          Sentence("check.roster_changed", "The roster's numbers changed since this list was made with them."));
    for (const shifts::PlayerKey& player : checks.without_shift)
      lines.push_back(
          Sentence("check.without_shift", "{} is on the roster and has no shift.", {shifts::PlayerName(player)}));
    for (const shifts::PlayerKey& player : checks.not_dressed_with_shift)
      lines.push_back(Sentence(
          "check.not_dressed", "{} is on the roster as not dressed and has a shift.", {shifts::PlayerName(player)}));
    for (const shifts::PlayerKey& player : checks.not_on_roster)
      lines.push_back(
          Sentence("check.not_on_roster", "{} has a shift and is not on the roster.", {shifts::PlayerName(player)}));
    for (const shifts::ListChecks::Crowded& crowded : checks.crowded) {
      const std::initializer_list<std::string> values = {
          SideWord(crowded.side),
          N(shifts::kSkatersOnTheIce),
          N(crowded.stretches),
          FormatTime(crowded.total_ms),
          FormatTime(crowded.longest.start_ms - times.origin_ms),
          FormatTime(crowded.longest.end_ms - times.origin_ms),
          N(crowded.most)};
      lines.push_back(
          list.play ? CountedSentence(
                          "check.crowded.play",
                          "{}: more than {} skaters are named in {} stretch of play, {} in all; the longest runs "
                          "from {} to {}, and {} are named at most.",
                          "{}: more than {} skaters are named in {} stretches of play, {} in all; the longest runs "
                          "from {} to {}, and {} are named at most.",
                          crowded.stretches,
                          values)
                    : CountedSentence(
                          "check.crowded",
                          "{}: more than {} skaters are named in {} stretch, {} in all; the longest runs from {} "
                          "to {}, and {} are named at most.",
                          "{}: more than {} skaters are named in {} stretches, {} in all; the longest runs from "
                          "{} to {}, and {} are named at most.",
                          crowded.stretches,
                          values));
    }
    for (const shifts::ListChecks::BackSoon& back : checks.back_soon)
      lines.push_back(Sentence(
          "check.back_soon",
          "{}: shifts {} and {} are {} apart.",
          {shifts::PlayerName(back.player), N(back.first), N(back.second), FormatTime(back.gap_ms)}));
    for (const shifts::ListChecks::LongShift& longest : checks.long_shifts)
      lines.push_back(Sentence(
          "check.long_shift",
          "{}: shift {} lasts {}.",
          {shifts::PlayerName(longest.player), N(longest.shift), FormatTime(longest.length_ms)}));
    add(Sentence("checks.heading.check", "To check"), std::move(lines));
    // The list's own warnings, as the document has them.
    add(Sentence("checks.heading.warnings", "Warnings of this list"), list.warnings);
  }

  // What the scan noted of the recording. Its evidence holds three of them as numbers; three more are flags
  // that a detected list repeats among its own warnings, so they are said here only while no list is shown.
  if (snapshot.evidence && (!snapshot.shown || ShowsRunsDetection(snapshot))) {
    std::vector<std::string> lines;
    const std::string looks = Meta(snapshot, shifts::evidence_key::kLooksPerSecond);
    if (!looks.empty() && std::strtod(looks.c_str(), nullptr) < snapshot.scan_warn_below_looks_per_second)
      lines.push_back(Sentence(
          "scan.few_looks",
          "The scanned archive gives {} looks a second, fewer than {}: with half the looks a detection was "
          "measured to find fewer shifts right.",
          {looks, shifts::NumberText(snapshot.scan_warn_below_looks_per_second)}));
    const std::string turned = Meta(snapshot, shifts::evidence_key::kLargestRotationDeg);
    if (!turned.empty() && std::strtod(turned.c_str(), nullptr) != 0)
      lines.push_back(Sentence(
          "scan.turned",
          "The Program picture is turned by up to {} degrees at moments of this recording: no reader was measured "
          "on a turned picture.",
          {turned}));
    const std::string skipped = Meta(snapshot, shifts::evidence_key::kInstantsSkipped);
    if (const long long count = std::strtoll(skipped.c_str(), nullptr, 10); count > 0)
      lines.push_back(CountedSentence(
          "scan.skipped",
          "{} moment of the recording has no Program camera or no rotation: its tracked boxes were not read.",
          "{} moments of the recording have no Program camera or no rotation: their tracked boxes were not read.",
          static_cast<size_t>(count),
          {N(count)}));
    if (!snapshot.shown) {
      if (Meta(snapshot, shifts::evidence_key::kAllowedDrawnPicture) == "1")
        lines.push_back(Sentence(
            "scan.drawn",
            "The recording drew into its own picture and was scanned on a person's word: a number that was drawn "
            "may have been read."));
      if (Meta(snapshot, shifts::evidence_key::kPlayRateUnfitted) == "1")
        lines.push_back(Sentence(
            "scan.rate",
            "The recording's frame rate is one the play model was not fitted on: the play and the periods are "
            "less sure."));
      if (Meta(snapshot, shifts::evidence_key::kDetectorBf16) == "1")
        lines.push_back(Sentence(
            "scan.bf16",
            "The recording's detector was a BF16 engine, which boxes some bodies twice: a detection was measured "
            "to score lower on such a recording."));
    }
    add(Sentence("checks.heading.scan", "What the scan noted"), std::move(lines));
  }

  if (!snapshot.shown)
    return groups;
  const shifts::ShiftList& list = snapshot.shown->list;
  const shifts::EffectiveList& effective = snapshot.shown->effective;

  // What the detection changed in the roster, for a person to confirm: each is a roster edit a solve takes.
  {
    std::vector<std::string> lines;
    for (const char* side : {"home", "away"}) {
      const std::optional<shifts::TeamReport>& report = std::string(side) == "home" ? list.home : list.away;
      if (!report)
        continue;
      std::vector<std::string> discovered;
      for (const shifts::DiscoveredNumber& number : report->discovered)
        discovered.push_back(number.number);
      if (!discovered.empty())
        lines.push_back(CountedSentence(
            "roster.discovered",
            "{}: number {} was found worn and is not on the roster.",
            "{}: numbers {} were found worn and are not on the roster.",
            discovered.size(),
            {SideWord(side), Joined(discovered)}));
      if (!report->replaced.empty())
        lines.push_back(CountedSentence(
            "roster.replaced",
            "{}: number {} is on the roster and was taken off for a number that was found.",
            "{}: numbers {} are on the roster and were taken off for numbers that were found.",
            report->replaced.size(),
            {SideWord(side), Joined(report->replaced)}));
      if (!report->never_read.empty())
        lines.push_back(CountedSentence(
            "roster.never_read",
            "{}: number {} is on the roster and was never read.",
            "{}: numbers {} are on the roster and were never read.",
            report->never_read.size(),
            {SideWord(side), Joined(report->never_read)}));
    }
    if (!list.off_roster.empty()) {
      std::vector<std::string> numbers;
      for (const shifts::OffRosterRow& row : list.off_roster)
        numbers.push_back(
            row.side.empty() ? row.number
                             : Sentence("roster.off_roster.side", "{} ({})", {row.number, SideWord(row.side)}));
      lines.push_back(CountedSentence(
          "roster.off_roster",
          "Number {} was read often and is on no roster.",
          "Numbers {} were read often and are on no roster.",
          numbers.size(),
          {Joined(numbers)}));
    }
    add(Sentence("checks.heading.roster", "What was found of the roster"), std::move(lines));
  }

  // The time nobody is named for, a side, and what the count assumes.
  {
    std::vector<std::string> lines;
    bool of_a_side = false;
    for (const shifts::UnnamedTime& unnamed : shifts::UnnamedTimes(list)) {
      of_a_side = of_a_side || !unnamed.side.empty();
      if (const std::optional<double> percent = shifts::UnnamedPercentOfPlay(list, unnamed))
        lines.push_back(CountedSentence(
            "unnamed.of_play",
            "{}: nobody is named for {} in {} stretch, {}% of the play.",
            "{}: nobody is named for {} in {} stretches, {}% of the play.",
            unnamed.stretches,
            {SideWord(unnamed.side), FormatTime(unnamed.length_ms), N(unnamed.stretches), PercentText(*percent)}));
      else
        lines.push_back(CountedSentence(
            "unnamed",
            "{}: nobody is named for {} in {} stretch.",
            "{}: nobody is named for {} in {} stretches.",
            unnamed.stretches,
            {SideWord(unnamed.side), FormatTime(unnamed.length_ms), N(unnamed.stretches)}));
    }
    if (of_a_side && list.source.kind == "detected")
      lines.push_back(Sentence(
          "unnamed.assumes",
          "A detection counts {} skaters a side at all times: during a penalty one place of the short side is "
          "nobody's.",
          {N(shifts::kSkatersOnTheIce)}));
    add(Sentence("checks.heading.unnamed", "Time nobody is named for"), std::move(lines));
  }

  // How much is for review, and how much a person has answered.
  {
    const size_t for_review =
        shifts::ShiftsToReview(effective, snapshot.settings.video, snapshot.settings.review).size();
    const std::vector<shifts::CandidateToReview> candidates = shifts::CandidatesToReview(list, effective);
    size_t idle = 0, answered = 0;
    for (const shifts::CandidateToReview& candidate : candidates)
      idle += !candidate.in_play;
    for (const shifts::EffectivePlayer& player : effective.players)
      for (const shifts::EffectiveShift& shift : player.shifts)
        answered += shifts::Answered(shift);
    std::vector<std::string> lines = {CountedSentence(
        "review.shifts", "{} shift is for review.", "{} shifts are for review.", for_review, {N(for_review)})};
    if (!candidates.empty())
      lines.push_back(CountedSentence(
          "review.candidates",
          "{} candidate is open: what one decoder shows and the vote drops.",
          "{} candidates are open: what one decoder shows and the vote drops.",
          candidates.size(),
          {N(candidates.size())}));
    if (idle > 0)
      lines.push_back(CountedSentence(
          "review.candidates.idle",
          "{} open candidate has no play in it.",
          "{} open candidates have no play in them.",
          idle,
          {N(idle)}));
    lines.push_back(CountedSentence(
        "review.answered",
        "{} shift is answered: a person dropped, added, confirmed or lengthened it.",
        "{} shifts are answered: a person dropped, added, confirmed or lengthened them.",
        answered,
        {N(answered)}));
    add(Sentence("checks.heading.review", "For review"), std::move(lines));
  }
  return groups;
}

} // namespace hm::ui::shift_videos
