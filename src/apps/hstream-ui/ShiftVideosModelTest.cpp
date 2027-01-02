// The Shift videos dialog without its widgets: the sentences, the five things a game can hold and the sixth
// answer, which list and which recording a read shows, the players' rows against the library's summary, one
// player's shifts and candidates, the four words of a video and the fifth while they are checked, the checks
// and warnings, a player's videos, the ticks, the settings' one source, a read that is stopped, and that a
// read leaves every file of a game as it was. The games are made up (ShiftVideosTestGame.h).
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "src/apps/hstream-ui/ShiftVideosModel.h"
#include "src/apps/hstream-ui/ShiftVideosTestGame.h"

using namespace hm::ui::shift_videos;
using namespace hm::ui::shift_videos::test;
namespace shifts = hm::shifts;

namespace {

bool Has(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// The two deliveries of a read; the test stops where a read does not make two.
struct Two {
  std::shared_ptr<const Snapshot> first, second;
};
Two ReadTwo(const fs::path& game, const Choice& choice = {}) {
  const auto delivered = Read(game, choice);
  expect(delivered.size() == 2, "a read delivers twice, and made " + std::to_string(delivered.size()));
  if (delivered.size() != 2) {
    std::cerr << "shift_videos_model_test cannot go on\n";
    std::exit(EXIT_FAILURE);
  }
  expect(!delivered[0]->videos_checked && delivered[1]->videos_checked, "the second delivery has the videos checked");
  return {delivered[0], delivered[1]};
}

// Every text a snapshot makes the dialog say, for the checks that hold all of them.
std::vector<std::string> EveryText(const Snapshot& snapshot) {
  std::vector<std::string> texts = {StateOf(snapshot).text, TimesLine(snapshot), TickedLine(snapshot, {})};
  for (const std::string& head : PlayerHeads(snapshot))
    texts.push_back(head);
  for (const std::string& head : ShiftHeads())
    texts.push_back(head);
  for (const Item& item : ListItems(snapshot))
    texts.push_back(item.text);
  for (const Item& item : ArchiveItems(snapshot))
    texts.push_back(item.text);
  std::vector<shifts::PlayerKey> everybody;
  for (const PlayerRow& row : PlayerRows(snapshot)) {
    for (const std::string& cell : row.cells)
      texts.push_back(cell);
    if (row.unnamed)
      continue;
    everybody.push_back(row.player);
    for (const ShiftRow& shift : ShiftRows(snapshot, row.player))
      for (const std::string& cell : shift.cells)
        texts.push_back(cell);
    for (const VideoRow& video : VideosOf(snapshot, row.player))
      texts.push_back(video.text);
  }
  texts.push_back(TickedLine(snapshot, everybody));
  for (const CheckGroup& group : ChecksAndWarnings(snapshot)) {
    texts.push_back(group.heading);
    for (const std::string& line : group.lines)
      texts.push_back(line);
  }
  for (const std::string& line : snapshot.log)
    texts.push_back(line);
  return texts;
}
void NoPlaceLeft(const Snapshot& snapshot, const std::string& what) {
  for (const std::string& text : EveryText(snapshot))
    expect(!Has(text, "{}"), what + ": a sentence has a place without its value: " + text);
}

const PlayerRow* RowOf(const std::vector<PlayerRow>& rows, const std::string& side, const std::string& number) {
  for (const PlayerRow& row : rows)
    if (!row.unnamed && row.player.side == side && row.player.number == number)
      return &row;
  return nullptr;
}

std::string Cells(const std::vector<std::string>& cells) {
  std::string text;
  for (size_t i = 0; i < cells.size(); ++i)
    text += (i == 0 ? "" : " | ") + cells[i];
  return text;
}

// ---- The sentences.

void Sentences() {
  same(Sentence("test.plain", "Nothing to fill."), "Nothing to fill.", "a sentence without a value");
  same(Sentence("test.two", "{} of {}", {"3", "14"}), "3 of 14", "values in the order given");
  same(Sentence("test.more_places", "{} and {}", {"one"}), "one and {}", "a place without a value stays as it is");
  same(Sentence("test.more_values", "{}", {"one", "two"}), "one", "a value without a place is left out");
  same(CountedSentence("test.counted", "{} shift", "{} shifts", 1, {"1"}), "1 shift", "the form for one");
  same(CountedSentence("test.counted", "{} shift", "{} shifts", 0, {"0"}), "0 shifts", "none takes the form for many");
  same(CountedSentence("test.counted", "{} shift", "{} shifts", 2, {"2"}), "2 shifts", "the form for many");

  same(SizeText(0), "0 B", "no byte");
  same(SizeText(999), "999 B", "the last size in bytes");
  same(SizeText(1000), "1.0 kB", "a thousand bytes");
  same(SizeText(999'949), "999.9 kB", "just under a megabyte");
  same(SizeText(999'950), "1.0 MB", "what rounds to a thousand kilobytes is a megabyte");
  same(SizeText(5'400'000'000), "5.4 GB", "a player's video");
  same(SizeText(999'950'000'000), "1.0 TB", "what rounds to a thousand gigabytes");
  same(SizeText(73'000'000'000'000), "73.0 TB", "the largest unit is kept");
}

// ---- What the game holds: the five, in the order a game gains them.

void States(const fs::path& scratch) {
  const fs::path game = NewGame(scratch, "states");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kNoRun, "a game without a telemetry database has no run a scan takes");
    expect(
        Has(line.text, "DriveGPT database") && Has(line.text, "completed run"),
        "it says what the game lacks: " + line.text);
    expect(line.age == ListAge::kNotAsked, "no list, no age");
    expect(PlayerRows(*read.second).empty() && ChecksAndWarnings(*read.second).empty(), "nothing else is shown");
    expect(
        TickedLine(*read.second, {}).empty() && TimesLine(*read.second).empty(),
        "and nothing is said of ticks or times");
    expect(read.second->recording == -1 && !read.second->run, "no recording is in view");
    expect(
        read.first->log.size() == 1 && read.first->log[0] == "Read game-a: no list is shown.",
        "a game without a list says so in one line, and nothing of a list nobody looked for");
    NoPlaceLeft(*read.second, "an empty game");
  }

  // A recording, and of its run only the stitched panorama: a scan reads neither.
  AddRecording(game, 3, "run-three");
  AddArchive(game, "game-a-stitched_output-with-audio-3.mp4");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kNoRun, "a run without an archive a scan reads is no run a scan takes");
    same(
        line.text,
        "Shifts cannot be detected in recording version 3: a detection reads the 4K Program copy or Program archive "
        "of the same run, and the game's folder holds none.",
        "what the run lacks, with the kinds the baseline names");
    expect(read.second->recording == 0 && read.second->run && read.second->run->name == "shifts-3", "the run in view");
  }

  // An archive of another run does not make this run one a scan takes.
  AddArchive(game, "game-a-program_4k_output-with-audio-2.mp4");
  expect(StateOf(*ReadTwo(game).second).state == GameState::kNoRun, "another run's archive is not this run's");

  AddArchive(game, kArchive4k);
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kNoEvidence, "a run and no evidence");
    same(
        line.text,
        std::string("No sweater numbers have been read from recording version 3 yet: detecting its shifts begins "
                    "with a scan of ") +
            kArchive4k + ".",
        "what the run lacks, with the archive a scan would read");
    expect(
        read.second->recordings.size() == 1 && read.second->recordings[0].scan_archives.size() == 1 &&
            read.second->recordings[0].scan_archives[0] == kArchive4k,
        "the run's archive that a scan reads");
  }

  AddEvidence(game, "shifts-3.evidence", {{shifts::evidence_key::kAllowedDrawnPicture, "1"}});
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kNoRoster, "evidence and no roster");
    same(
        line.text,
        std::string("Sweater numbers were read from recording version 3, in ") + kArchive4k +
            ". The game has no roster yet: shifts are worked out once somebody says which numbers one side wore. The "
            "owner's own side is enough.",
        "what the game lacks after a scan");
    same(read.second->evidence_name, "shifts-3.evidence", "the evidence in view");
    // With no list the scan's flags are said: nothing else would.
    const auto groups = ChecksAndWarnings(*read.second);
    expect(groups.size() == 1 && groups[0].heading == "What the scan noted", "the scan's notes are the only group");
    if (groups.size() == 1)
      expect(
          groups[0].lines.size() == 1 && Has(groups[0].lines[0], "drew into its own picture"),
          "a picture the run drew into is said while no list says it");
    NoPlaceLeft(*read.second, "a scanned game");
  }

  // A roster that lists nobody is no roster.
  SetRoster(game, "", "", "home");
  expect(StateOf(*ReadTwo(game).second).state == GameState::kNoRoster, "a roster without a player is none");
  SetRoster(game, "4,17", "", "home");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kNoList, "evidence, a roster and no list");
    same(
        line.text,
        std::string("Sweater numbers were read from recording version 3, in ") + kArchive4k +
            ". The game has a roster, and no shifts have been worked out from the two yet.",
        "what the game lacks with a roster");
  }

  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  expect(roster.ok(), "the roster reads");
  SaveList(game, DetectedList(shifts::RosterSha256(roster->roster)), "shifts-3");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kList && line.age == ListAge::kCurrent, "a list, current");
    same(
        line.text,
        "shifts-3 holds the shifts detected in recording version 3, made 2026-12-29T03:12:45Z. It was made with the "
        "roster as it is now.",
        "the list, and that it is current");
    same(read.second->list_name, "shifts-3", "the game's choice is its detection");
    expect(read.second->shown.has_value() && read.second->recording == 0, "with its recording in view");
  }

  // The roster gains a number: the list is of another roster now.
  SetRoster(game, "4,17,22", "", "home");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kList && line.age == ListAge::kOld, "a list, old");
    expect(
        Has(line.text, "The roster's numbers have changed since") && !Has(line.text, "as it is now"),
        "it says why the list is old: " + line.text);
    bool said = false;
    for (const CheckGroup& group : ChecksAndWarnings(*read.second))
      for (const std::string& check : group.lines)
        said = said || check == "The roster's numbers changed since this list was made with them.";
    expect(said, "and the checks say it too");
  }

  // A list that does not record its roster is neither current nor old, and the owner's side alone changes
  // nothing of what a list was made with.
  SaveList(game, DetectedList(""), "shifts-3");
  expect(StateOf(*ReadTwo(game).second).age == ListAge::kNotAsked, "a list that records no roster is not aged");
  shifts::ShiftList ungenerated = DetectedList("");
  ungenerated.source.generator.reset();
  SaveList(game, ungenerated, "shifts-3");
  expect(
      StateOf(*ReadTwo(game).second).age == ListAge::kNotAsked,
      "nor is a list that does not record what it was made with at all");
  SaveList(game, DetectedList(shifts::RosterSha256(shifts::LoadRoster(shifts::RosterPath(game))->roster)), "shifts-3");
  SetRoster(game, "4,17,22", "", "away");
  expect(
      StateOf(*ReadTwo(game).second).age == ListAge::kCurrent,
      "the owner's side is no part of what a list was made with");

  // The roster is gone: a list that records the roster it was made with is not said to be of the roster as
  // it is now, and not to be old.
  fs::remove(shifts::RosterPath(game));
  {
    const StateLine line = StateOf(*ReadTwo(game).second);
    expect(
        line.state == GameState::kList && line.age == ListAge::kNotAsked && !Has(line.text, "as it is now") &&
            !Has(line.text, "have changed since"),
        "a list whose roster is gone is neither current nor old: " + line.text);
  }
  SetRoster(game, "4,17,22", "", "away");

  // A person's statements are counted in what is said of the list.
  Correct(game, {Say(shifts::StatementKind::kOn, "home:17", 30, 41)}, DetectedList("").clock);
  expect(
      Has(StateOf(*ReadTwo(game).second).text, " 1 statement of a person applies to it."),
      "one statement is said in the form for one");
  Correct(game, {Say(shifts::StatementKind::kOffShift, "away:12", 42, 55)}, DetectedList("").clock);
  expect(
      Has(StateOf(*ReadTwo(game).second).text, " 2 statements of a person apply to it."), "two in the form for many");

  // A list that does not read: the sixth answer, and the reader's own sentence in the log.
  Spit(shifts::ListPath(game, "shifts-3"), "{ no list");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kUnreadable, "a list that does not read is said as that");
    same(line.text, "shifts-3 cannot be shown. The log says why.", "with the way to the reason");
    expect(!read.second->shown && !read.second->list_fault.empty(), "nothing of it is shown");
    bool logged = false;
    for (const std::string& logged_line : read.first->log)
      logged = logged || Has(logged_line, "shifts-3.json");
    expect(logged, "the log names the file");
    expect(PlayerRows(*read.second).empty(), "no player of a list that does not read");
  }

  // Evidence that does not say which archive it was read from is said without one.
  const fs::path unnamed_archive = NewGame(scratch, "evidence-without-archive");
  AddRecording(unnamed_archive, 3, "run-three");
  AddArchive(unnamed_archive, kArchive4k);
  AddEvidence(unnamed_archive, "shifts-3.evidence", {}, "");
  same(
      StateOf(*ReadTwo(unnamed_archive).second).text,
      "Sweater numbers were read from recording version 3. The game has no roster yet: shifts are worked out once "
      "somebody says which numbers one side wore. The owner's own side is enough.",
      "evidence that names no archive");
}

// ---- An imported list, and a game that leaves more than one list to choose from.

void Imports(const fs::path& scratch) {
  const fs::path game = NewGame(scratch, "imports");
  AddArchive(game, kArchive4k);
  SaveList(game, ImportedList(), "imported-first");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(line.state == GameState::kList && line.age == ListAge::kNotAsked, "an import is a list and has no age");
    same(
        line.text,
        "imported-first holds shifts imported from a table, made 2026-12-30T10:00:00Z.",
        "what an imported list is");
    same(read.second->list_name, "imported-first", "the game's only list is its choice");
    expect(read.second->recording == -1, "an import needs no recording");

    const auto rows = PlayerRows(*read.second);
    expect(rows.size() == 3, "two players and the row of a number both sides wear");
    if (rows.size() == 3) {
      expect(rows[2].unnamed && rows[2].player.side.empty(), "the third row has no side");
      same(rows[2].cells[kPlayerSide], "Either side", "and says so");
      same(rows[2].cells[kPlayerNumber], "unnamed", "it is nobody's");
      same(rows[2].cells[kPlayerShifts], "1 stretch", "its stretches, in the form for one");
      same(rows[2].cells[kPlayerOnIce], "00:00:05.000", "and its time");
      same(rows[2].cells[kPlayerInPlay], "", "a list without play has no share of it");
      expect(!rows[2].sweater, "no side, no sweater");
    }
    // Times are positions in the list's own archive, which begins two seconds into the game.
    const auto shift_rows = ShiftRows(*read.second, {"home", "17"});
    expect(shift_rows.size() == 2, "the player's two shifts");
    if (shift_rows.size() == 2) {
      same(shift_rows[0].cells[kShiftStart], "00:00:06.000", "a start is counted from the archive's first picture");
      same(shift_rows[0].cells[kShiftEnd], "00:00:18.000", "and so is an end");
      same(shift_rows[0].cells[kShiftLength], "00:00:12.000", "a length is a length");
      same(shift_rows[0].cells[kShiftState], "imported", "an import's shift");
      same(shift_rows[0].cells[kShiftPeriod], "", "a list without periods names none");
      same(shift_rows[0].cells[kShiftReads], "", "a list that states no reads shows none");
      expect(shift_rows[0].start_ms == 8000 && shift_rows[0].end_ms == 20000, "the row keeps game time");
    }
    same(TimesLine(*read.second), std::string("Times are positions in ") + kArchive4k + ".", "what the times are");

    bool off_roster = false, unnamed = false, assumes = false;
    for (const CheckGroup& group : ChecksAndWarnings(*read.second))
      for (const std::string& check : group.lines) {
        off_roster = off_roster || check == "Numbers 66 (Home), 3 were read often and are on no roster.";
        unnamed = unnamed || check == "Either side: nobody is named for 00:00:05.000 in 1 stretch.";
        assumes = assumes || Has(check, "skaters a side at all times");
      }
    expect(off_roster, "the numbers an import read often and no roster holds");
    expect(unnamed, "the time of a number both sides wear, without a share of play");
    expect(!assumes, "an import assumes nothing of how many skaters a side has");
    NoPlaceLeft(*read.second, "an imported list");
  }

  // A second import: the game leaves two to choose from, and the tool's rule names none.
  SaveList(game, ImportedList(), "imported-second");
  {
    const Two read = ReadTwo(game);
    const StateLine line = StateOf(*read.second);
    expect(!read.second->shown && read.second->list_name.empty(), "no list is shown where the game leaves two");
    expect(
        read.first->log.size() == 2 &&
            Has(read.first->log[0], "the game has 2 imported lists and no detected one: name one of"),
        "the log has the chooser's own sentence: " + (read.first->log.empty() ? std::string() : read.first->log[0]));
    expect(line.state == GameState::kNoRun, "and the state is what its recordings give");
    expect(Has(line.text, "The game has 2 lists: choose one under Shifts from."), "with the way on: " + line.text);
    const auto items = ListItems(*read.second);
    expect(
        items.size() == 2 && items[0].value == "imported-first" && items[1].value == "imported-second",
        "both are offered");
    if (items.size() == 2)
      same(items[0].text, "imported-first: imported", "an import's entry");

    // A person chooses one.
    const Choice chosen = WithList(*read.second, {}, "imported-second");
    expect(chosen.list == "imported-second" && chosen.database.empty(), "an imported list moves no recording");
    const Two of_choice = ReadTwo(game, chosen);
    same(of_choice.second->list_name, "imported-second", "the list a person chose is shown");
    expect(StateOf(*of_choice.second).state == GameState::kList, "and is the state");
  }

  // A list a person chose that is gone since: the game's choice again.
  fs::remove(shifts::ListPath(game, "imported-second"));
  {
    Choice gone;
    gone.list = "imported-second";
    same(
        ReadTwo(game, gone).second->list_name,
        "imported-first",
        "a chosen list that is gone gives way to the game's choice");
  }
}

// ---- Which recording and which list: the three selectors.

void Selectors(const fs::path& scratch) {
  const fs::path game = NewGame(scratch, "selectors");
  AddRecording(game, 3, "run-three");
  AddRecording(game, 4, "run-four", "", "2026-12-09T19:00:00Z");
  AddRecording(game, 5, "run-five", "--lookahead", "2026-12-10T19:00:00Z");
  AddArchive(game, kArchive4k);
  AddArchive(game, "game-a-program_8k_output-with-audio-4.mp4");
  AddArchive(game, "game-a-program_4k_output-with-audio-4.mp4");
  SetRoster(game, "4,17", "5,12", "home");
  SaveList(game, DetectedList(""), "shifts-3");
  SaveList(game, ImportedList(), "imported-first");

  {
    // Nothing chosen: the game's choice is its detection, and the recording in view is that run.
    const Two read = ReadTwo(game);
    same(read.second->list_name, "shifts-3", "the detection of the highest run that has one");
    expect(read.second->recordings.size() == 3, "three recordings, the newest first");
    if (read.second->recordings.size() == 3) {
      expect(read.second->recordings[0].published.generation == 5, "the newest first");
      expect(read.second->recordings[0].published.planned_camera, "a lookahead run is marked as planned");
      expect(
          read.second->recordings[read.second->recording].database_name == kDatabase3,
          "the recording in view is the list's run");
      // Run 4 has a 4K copy and a master: a scan reads them in the order the baseline names the kinds.
      const Recording& four = read.second->recordings[1];
      expect(
          four.scan_archives.size() == 2 && four.scan_archives[0] == "game-a-program_4k_output-with-audio-4.mp4" &&
              four.scan_archives[1] == "game-a-program_8k_output-with-audio-4.mp4",
          "a run's archives in the order a scan tries them");
      expect(read.second->recordings[0].scan_archives.empty(), "a labelled run has no archive without its label");
    }
    const auto lists = ListItems(*read.second);
    expect(lists.size() == 2, "the detection, then the import");
    if (lists.size() == 2) {
      same(lists[0].text, "shifts-3: detected in recording version 3", "a detection's entry");
      same(lists[1].value, "imported-first", "the import is second");
    }
    const auto archives = ArchiveItems(*read.second);
    expect(archives.size() == 4 && archives[0].value.empty(), "Automatic, then the game's three archives");
    if (archives.size() == 4) {
      same(archives[0].text, "Automatic", "the first entry names no archive");
      // The catalog's order: the Program archives, then the 4K copies, each with the highest number first.
      same(archives[1].text, "game-a-program_8k_output-with-audio-4.mp4 (Program archive)", "a master");
      same(archives[2].text, "game-a-program_4k_output-with-audio-4.mp4 (4K Program copy)", "a 4K copy");
      same(archives[3].value, kArchive4k, "run 3's 4K copy is last");
    }

    // A person picks recording 4: its own detection is shown, and it has none.
    const Choice four = WithRecording({}, "game-a_telemetry-4.db", "run-four");
    const Two of_four = ReadTwo(game, four);
    expect(!of_four.second->shown, "a recording without a detection shows no list");
    expect(
        of_four.second->recordings[of_four.second->recording].published.generation == 4,
        "the chosen recording is in view");
    const StateLine line = StateOf(*of_four.second);
    expect(line.state == GameState::kNoEvidence, "and the state is that recording's");
    expect(
        Has(line.text, "The game has 2 lists: choose one under Shifts from."),
        "with the game's other lists: " + line.text);

    // He picks recording 3, which has a detection: that list is shown, though he named none.
    const Two of_three = ReadTwo(game, WithRecording({}, kDatabase3, "run-three"));
    same(of_three.second->list_name, "shifts-3", "a chosen recording shows its own detection");
    expect(
        of_three.second->shown.has_value() &&
            of_three.second->recordings[of_three.second->recording].database_name == kDatabase3,
        "with that recording in view");
    // He picks the lookahead run, which the game itself would never put in view: it is in view all the same.
    const Two of_five = ReadTwo(game, WithRecording({}, read.second->recordings[0].database_name, "run-five"));
    expect(
        !of_five.second->shown && of_five.second->recordings[of_five.second->recording].published.generation == 5,
        "a chosen recording is in view whatever the game would choose");

    // He picks the detected list: Recording moves to its run.
    const Choice back = WithList(*of_four.second, four, "shifts-3");
    expect(
        back.database == kDatabase3 && back.run_id == "run-three" && back.list == "shifts-3",
        "a detected list moves Recording to its run");
    const Two of_back = ReadTwo(game, back);
    expect(
        of_back.second->recordings[of_back.second->recording].database_name == kDatabase3 && of_back.second->shown,
        "and both are in view");
    // He picks the import while recording 4 is chosen: the recording stays.
    const Choice import = WithList(*of_four.second, four, "imported-first");
    expect(
        import.database == "game-a_telemetry-4.db" && import.list == "imported-first",
        "an import leaves Recording alone");
    const Two of_import = ReadTwo(game, import);
    same(of_import.second->list_name, "imported-first", "the import is shown");
    expect(
        of_import.second->recordings[of_import.second->recording].published.generation == 4,
        "with the chosen recording in view");
    // He picks the import where he picked no recording: the recording that was in view stays, which is the
    // detection's run 3, though the game's newest recording that is not planned is run 4.
    const Choice unpicked = WithList(*read.second, {}, "imported-first");
    expect(
        unpicked.database == kDatabase3 && unpicked.run_id == "run-three" && unpicked.list == "imported-first",
        "an import picked where no recording was picked names the recording in view: " + unpicked.database);
    const Two of_unpicked = ReadTwo(game, unpicked);
    same(of_unpicked.second->list_name, "imported-first", "the import is shown where no recording was picked");
    expect(
        of_unpicked.second->recording >= 0 &&
            of_unpicked.second->recordings[of_unpicked.second->recording].database_name == kDatabase3,
        "with the recording that was in view, not the game's newest unplanned one");
    // A recording he picked is kept whatever the snapshot still shows: his pick of recording 4 against the
    // snapshot of nothing chosen, which has run 3 in view, as while the read of that pick is under way.
    const Choice meanwhile = WithList(*read.second, four, "imported-first");
    expect(
        meanwhile.database == "game-a_telemetry-4.db" && meanwhile.run_id == "run-four",
        "an import keeps the recording a person picked, not the one a snapshot still has in view");
    // A recording chosen after a list lets the list go.
    expect(
        WithRecording(import, "game-a_telemetry-4.db", "run-four").list.empty(), "a recording shows its own detection");
  }

  // The list's database is gone: the list is still the game's choice, and no recording is in view for it.
  fs::remove(game / kDatabase3);
  {
    const Two read = ReadTwo(game);
    same(read.second->list_name, "shifts-3", "a detection is shown whether or not its database is still there");
    expect(read.second->recording == -1, "no recording of it is in view");
    expect(read.second->run && read.second->run->run == 3, "the run in view is the list's");
    const Choice moved = WithList(*read.second, WithRecording({}, "game-a_telemetry-4.db", "run-four"), "shifts-3");
    expect(moved.database.empty() && moved.run_id.empty(), "a detected list whose database is gone names no recording");
    // The import picked here, where no recording is in view to keep: the choice names none, and the read puts
    // in view what it does under an import nobody picked a recording for, the newest that is not planned.
    const Choice import = WithList(*read.second, {}, "imported-first");
    expect(
        import.database.empty() && import.run_id.empty() && import.list == "imported-first",
        "an import picked where no recording is in view names none");
    const Two of_import = ReadTwo(game, import);
    same(of_import.second->list_name, "imported-first", "the import is shown where no recording was in view");
    expect(
        of_import.second->recording >= 0 &&
            of_import.second->recordings[of_import.second->recording].published.generation == 4,
        "and the game's newest unplanned recording comes into view");
  }

  // Without a detection the recording in view is the newest that is not planned.
  fs::remove(shifts::ListPath(game, "shifts-3"));
  fs::remove(shifts::ListPath(game, "imported-first"));
  std::string lookahead;
  {
    const Two read = ReadTwo(game);
    expect(read.second->recording == 1, "the newest unplanned recording is in view, not the lookahead run before it");
    same(read.second->recordings[1].database_name, "game-a_telemetry-4.db", "which is run 4");
    lookahead = read.second->recordings[0].database_name;
  }

  // Where every recording is planned, the newest is in view.
  fs::remove(game / "game-a_telemetry-4.db");
  {
    const Two read = ReadTwo(game);
    expect(
        read.second->recordings.size() == 1 && read.second->recording == 0 &&
            read.second->recordings[0].published.planned_camera,
        "the one recording, a planned one, is in view");
  }

  // No recording at all, an import, and the evidence of one run: the import names no run, and the evidence
  // says which run it is of.
  fs::remove(game / lookahead);
  AddEvidence(game, "shifts-3.evidence");
  SaveList(game, ImportedList(), "imported-first");
  {
    const Two read = ReadTwo(game);
    same(read.second->list_name, "imported-first", "the import is the game's only list");
    expect(
        read.second->recording == -1 && read.second->run && read.second->run->name == "shifts-3" &&
            read.second->evidence_name == "shifts-3.evidence",
        "the evidence is found, and its run is the run in view");
  }
}

// ---- The game with everything: the players against the library's summary, the videos' words.

void Players(const fs::path& game) {
  const Two read = ReadTwo(game);
  const Snapshot& snapshot = *read.second;
  expect(snapshot.shown.has_value(), "the full game shows its list");
  if (!snapshot.shown)
    return;
  const shifts::ShiftList& list = snapshot.shown->list;
  const shifts::EffectiveList& effective = snapshot.shown->effective;
  const std::vector<PlayerRow> rows = PlayerRows(snapshot);

  // Home's players in the list's order, home's unnamed time, then away's.
  std::string order;
  for (const PlayerRow& row : rows)
    order += (order.empty() ? "" : " ") + (row.unnamed ? row.player.side + ":unnamed" : shifts::PlayerName(row.player));
  same(order, "home:17 home:4 home:31 home:u1 home:unnamed away:5 away:12 away:unnamed", "the rows' order");

  const std::vector<std::string> heads = PlayerHeads(snapshot);
  same(
      Cells(heads),
      " | Side | Number | Role | Shifts | On ice | In play | Read | In the video | Left out | To review | Candidates | "
      "Video",
      "the players' heads");

  // Every player's counts and times are the library's summary of him.
  for (const shifts::EffectivePlayer& player : effective.players) {
    const PlayerRow* row = RowOf(rows, player.side, player.number);
    const std::string who = shifts::PlayerName(player);
    expect(row != nullptr, who + " has a row");
    if (!row)
      continue;
    const shifts::PlayerSummary summary =
        shifts::Summarize(player, list, snapshot.settings.video, snapshot.settings.review);
    expect(row->cells.size() == static_cast<size_t>(kPlayerColumns), who + " has a cell a column");
    same(row->cells[kPlayerTicked], "", who + ": the ticks' cell has no text");
    same(row->cells[kPlayerNumber], player.number, who + ": the number");
    same(row->cells[kPlayerShifts], std::to_string(summary.shifts), who + ": shifts");
    same(
        row->cells[kPlayerOnIce],
        summary.shifts > 0 ? shifts::FormatTime(summary.on_ice_ms) : std::string(),
        who + ": on ice");
    same(
        row->cells[kPlayerInPlay],
        summary.shifts > 0 ? shifts::FormatTime(summary.in_play_ms) : std::string(),
        who + ": in play");
    same(
        row->cells[kPlayerRead],
        summary.on_ice_ms > 0 ? std::to_string(100 * summary.read_ms / summary.on_ice_ms) + "%" : std::string(),
        who + ": read");
    same(row->cells[kPlayerInVideo], std::to_string(summary.in_video), who + ": in the video");
    same(row->cells[kPlayerToReview], std::to_string(summary.to_review), who + ": to review");
    same(row->cells[kPlayerCandidates], std::to_string(summary.candidates), who + ": candidates");
    expect(row->sweater.has_value(), who + ": his side's sweater colour");
  }

  // The rows by hand, for what the summary does not say.
  if (const PlayerRow* seventeen = RowOf(rows, "home", "17")) {
    same(seventeen->cells[kPlayerSide], "Home", "a side's word");
    same(seventeen->cells[kPlayerRole], "skater", "a skater");
    same(seventeen->cells[kPlayerShifts], "3", "home:17 has three shifts");
    // 8 to 18, 30 to 41 and 44 to 52: 29 seconds, of which the last shift's eight have no read.
    same(seventeen->cells[kPlayerOnIce], "00:00:29.000", "his time on the ice, less what a person cut");
    same(seventeen->cells[kPlayerInPlay], "00:00:27.000", "his time in play");
    same(seventeen->cells[kPlayerRead], "72%", "the share a read supports, rounded down");
    same(seventeen->cells[kPlayerInVideo], "2", "the edited and the confirmed shift");
    same(seventeen->cells[kPlayerLeftOut], "1 without a read", "why the third is left out");
    same(seventeen->cells[kPlayerCandidates], "2", "his two open candidates");
    expect(seventeen->sweater && (*seventeen->sweater)[0] == 200 && (*seventeen->sweater)[2] == 30, "home's sweaters");
  }
  if (const PlayerRow* goalie = RowOf(rows, "home", "31")) {
    same(goalie->cells[kPlayerRole], "goalie", "a goalie");
    same(goalie->cells[kPlayerShifts], "0", "who has no shift");
    same(goalie->cells[kPlayerOnIce] + goalie->cells[kPlayerInPlay], "", "and no time");
    same(goalie->cells[kPlayerRead], "", "and no share");
    same(goalie->cells[kPlayerLeftOut], "", "and nothing left out");
    same(goalie->cells[kPlayerVideo], "none", "and no video");
  }
  if (const PlayerRow* numberless = RowOf(rows, "home", "u1"))
    same(numberless->cells[kPlayerShifts], "0", "a player without a number is listed without shifts");
  if (const PlayerRow* twelve = RowOf(rows, "away", "12")) {
    same(twelve->cells[kPlayerSide], "Away", "the other side");
    same(twelve->cells[kPlayerLeftOut], "1 dropped", "a dropped shift is left out as that");
    same(twelve->cells[kPlayerVideo], "none", "no video");
    expect(twelve->video_file.empty() && twelve->video_bytes == 0, "and no file");
    expect(twelve->sweater && (*twelve->sweater)[0] == 20, "away's sweaters");
  }

  // The unnamed rows: two stretches of home's that overlap are two stretches and one time.
  for (const PlayerRow& row : rows) {
    if (!row.unnamed)
      continue;
    const shifts::UnnamedTime unnamed = shifts::UnnamedTimeOf(list, row.player.side);
    same(row.cells[kPlayerNumber], "unnamed", "an unnamed row");
    same(row.cells[kPlayerOnIce], shifts::FormatTime(unnamed.length_ms), "its time is the library's");
    expect(row.video_file.empty() && row.cells[kPlayerVideo].empty(), "it has no video");
    if (row.player.side == "home") {
      same(row.cells[kPlayerShifts], "2 stretches", "home's two stretches");
      same(row.cells[kPlayerOnIce], "00:00:07.000", "counted once where they overlap");
      // Seven seconds of forty seconds of play.
      same(row.cells[kPlayerInPlay], "17.5% of the play", "its share of the play");
    } else {
      same(row.cells[kPlayerShifts], "1 stretch", "away's one");
    }
  }

  // The four words of a video, and the fifth while the read still checks.
  const auto video_of = [&](const Snapshot& of, const std::string& side, const std::string& number) {
    const std::vector<PlayerRow> of_rows = PlayerRows(of);
    const PlayerRow* row = RowOf(of_rows, side, number);
    return row ? row->cells[kPlayerVideo] : std::string("no row");
  };
  expect(
      Has(video_of(*read.first, "home", "17"), "checking: game-a-shifts-home-17-program_4k-3-v2.mp4 ("),
      "before the videos are checked a video says so: " + video_of(*read.first, "home", "17"));
  same(video_of(*read.first, "away", "12"), "none", "no video is none at once");
  expect(
      Has(video_of(snapshot, "home", "17"), "out of date: game-a-shifts-home-17-program_4k-3-v2.mp4 ("),
      "a video a cut would write otherwise: " + video_of(snapshot, "home", "17"));
  expect(
      Has(video_of(snapshot, "home", "4"), "current: game-a-shifts-home-4-program_4k-3-v1.mp4 ("),
      "a video a cut would write again: " + video_of(snapshot, "home", "4"));
  expect(
      Has(video_of(snapshot, "away", "5"), "not checked: game-a-shifts-away-5-program_mobile-3-v1.mp4 ("),
      "a video whose archive is gone: " + video_of(snapshot, "away", "5"));
  same(video_of(snapshot, "away", "12"), "none", "no video");
  // The words are the library's four.
  for (const auto& [state, row] :
       {std::pair{shifts::VideoState::kOutOfDate, video_of(snapshot, "home", "17")},
        std::pair{shifts::VideoState::kCurrent, video_of(snapshot, "home", "4")},
        std::pair{shifts::VideoState::kNotChecked, video_of(snapshot, "away", "5")},
        std::pair{shifts::VideoState::kNone, video_of(snapshot, "away", "12")}})
    expect(
        row.rfind(shifts::VideoStateName(state), 0) == 0,
        std::string("the video's word is the library's: ") + shifts::VideoStateName(state));
  // The size in the row is the file's.
  if (const PlayerRow* four = RowOf(rows, "home", "4")) {
    const uint64_t bytes = fs::file_size(game / shifts::kVideoDirectory / four->video_file);
    expect(four->video_bytes == bytes && bytes > 0, "the row knows its video's size");
    expect(Has(four->cells[kPlayerVideo], "(" + SizeText(bytes) + ")"), "and shows it");
  }
  // The archive that did not open is said once, in the second delivery's log. The game has five videos; the
  // one that was cut from that archive was not checked and is not counted among those that were.
  size_t unchecked = 0;
  for (const std::string& line : read.second->log)
    unchecked += Has(line, std::string("whether the videos cut from ") + kArchiveMobile);
  expect(unchecked == 1, "one line says which archive did not open");
  expect(read.second->videos.videos.size() == 5, "the game has five videos");
  expect(
      read.second->log.size() == 2 &&
          read.second->log.back() == "Checked whether 4 videos are the ones a cut would write now.",
      "and one how many videos were checked: " + (read.second->log.empty() ? std::string() : read.second->log.back()));
  same(read.first->log.back(), "Read game-a: showing shifts-3.", "the first delivery says what is shown");

  // Cut from: with an archive chosen, the row's video is the newest that was cut from it.
  Choice of_mobile;
  of_mobile.archive = kArchiveMobile;
  const Two mobile = ReadTwo(game, of_mobile);
  same(video_of(*mobile.second, "home", "17"), "none", "home:17 has no video of the mobile copy");
  expect(Has(video_of(*mobile.second, "away", "5"), "game-a-shifts-away-5-program_mobile-3-v1.mp4"), "away:5 has");

  // The ticks: nobody, a player without a video, players with one.
  same(TickedLine(snapshot, {}), "No player is ticked.", "nobody is ticked");
  same(TickedLine(snapshot, {{"away", "12"}}), "1 player is ticked; he has no video.", "one player without a video");
  same(
      TickedLine(snapshot, {{"away", "12"}, {"home", "31"}}),
      "2 players are ticked; none of them has a video.",
      "two without");
  const uint64_t seventeen_bytes = RowOf(rows, "home", "17") ? RowOf(rows, "home", "17")->video_bytes : 0;
  const uint64_t four_bytes = RowOf(rows, "home", "4") ? RowOf(rows, "home", "4")->video_bytes : 0;
  same(
      TickedLine(snapshot, {{"home", "17"}}),
      "1 player is ticked; his newest video is " + SizeText(seventeen_bytes) + ".",
      "one player's video");
  same(
      TickedLine(snapshot, {{"home", "17"}, {"home", "4"}, {"away", "12"}, {"home", "99"}}),
      "3 players are ticked; their newest videos are " + SizeText(seventeen_bytes + four_bytes) + " in all.",
      "the videos of the ticked players of the list, added up");
  NoPlaceLeft(*read.first, "the full game before its videos are checked");
  NoPlaceLeft(snapshot, "the full game");
}

// ---- One player's shifts and candidates, and his videos.

void Shifts(const fs::path& game) {
  const Two read = ReadTwo(game);
  const Snapshot& snapshot = *read.second;
  same(
      Cells(ShiftHeads()),
      "Shift | Period | Start | End | Length | Confidence | Reads | State | In the video | For review",
      "the shifts' heads");
  const std::vector<ShiftRow> rows = ShiftRows(snapshot, {"home", "17"});
  expect(rows.size() == 5, "three shifts and two candidates");
  if (rows.size() == 5) {
    same(
        Cells(rows[0].cells),
        "1 | 1 | 00:00:08.000 | 00:00:18.000 | 00:00:10.000 | 0.93 | 12 | edited | yes | ",
        "a shift a person cut shorter: still the detection's, in the video");
    same(
        Cells(rows[1].cells),
        "2 | 2 | 00:00:30.000 | 00:00:41.000 | 00:00:11.000 | 0.41 | 2 | confirmed | yes | ",
        "a shift a person confirmed is in the video however unsure it was");
    same(
        Cells(rows[2].cells),
        "3 | 2 | 00:00:44.000 | 00:00:52.000 | 00:00:08.000 | 0.90 | no read | detected | no: no read of the number | "
        "yes",
        "a shift without a read is left out and is for review");
    same(
        Cells(rows[3].cells),
        "c1 | 1 | 00:00:21.000 | 00:00:24.000 | 00:00:03.000 | 0.60 | 1 | candidate, shown by lineup alone | no: a "
        "candidate | yes",
        "a candidate with play in it");
    same(
        Cells(rows[4].cells),
        "c2 | 1 | 00:00:26.000 | 00:00:28.500 | 00:00:02.500 | 0.70 |  | candidate, shown by paths alone, no play in "
        "it | no: a candidate | yes",
        "a candidate in a stoppage says that no play is in it");
    expect(
        !rows[0].candidate && rows[0].number == 1 && rows[3].candidate && rows[3].number == 1,
        "a row knows what it is");
  }
  // Every row's words are the library's answers.
  const shifts::EffectivePlayer* player = shifts::FindPlayer(snapshot.shown->effective, {"home", "17"});
  expect(player != nullptr, "home:17 is in the list");
  if (player && rows.size() >= player->shifts.size())
    for (size_t i = 0; i < player->shifts.size(); ++i) {
      const shifts::EffectiveShift& shift = player->shifts[i];
      same(rows[i].cells[kShiftState], shifts::ShiftStateName(shift.state), "a state's word is the library's");
      expect(
          (rows[i].cells[kShiftInVideo] == "yes") == shifts::InPlayersVideo(shift, snapshot.settings.video),
          "in the video where the library says so");
      expect(
          (rows[i].cells[kShiftForReview] == "yes") ==
              shifts::ForReview(shift, snapshot.settings.video, snapshot.settings.review),
          "for review where the library says so");
    }

  // The other reasons a video leaves a shift out, and the other states.
  const auto away = ShiftRows(snapshot, {"away", "12"});
  expect(away.size() == 2, "away:12 has two shifts");
  if (away.size() == 2) {
    same(away[1].cells[kShiftState], "dropped", "a dropped shift keeps its row");
    same(away[1].cells[kShiftNumber], "2", "and its number");
    same(away[1].cells[kShiftInVideo], "no: dropped", "and is in no video");
    same(away[1].cells[kShiftForReview], "", "and is not for review");
  }
  const auto four = ShiftRows(snapshot, {"home", "4"});
  expect(four.size() == 2, "home:4 has his shift and the one a person added");
  if (four.size() == 2) {
    same(four[1].cells[kShiftState], "added", "an added shift");
    same(four[1].cells[kShiftConfidence], "1.00", "is as sure as a person's word");
    same(four[1].cells[kShiftReads], "", "and states no reads");
  }
  expect(ShiftRows(snapshot, {"home", "31"}).empty(), "a goalie has no rows");
  expect(ShiftRows(snapshot, {"home", "99"}).empty(), "a player the list does not hold has none");
  same(
      TimesLine(snapshot),
      std::string("Times are positions in ") + kArchive4k + ". Periods are estimated from the play.",
      "what the times are, and that periods are estimates");

  // An unsure shift nobody confirmed, in a game of its own.
  const fs::path unsure = NewGame(game.parent_path().parent_path(), "unsure");
  shifts::ShiftList list = DetectedList("");
  list.source.archive.reset();
  list.clock.origin_ns.reset();
  list.clock.origin_source.clear();
  list.periods.clear();
  SaveList(unsure, list, "shifts-3");
  const Two of_unsure = ReadTwo(unsure);
  const auto unconfirmed = ShiftRows(*of_unsure.second, {"home", "17"});
  expect(unconfirmed.size() == 5, "the same player without a person's word");
  if (unconfirmed.size() == 5) {
    same(unconfirmed[1].cells[kShiftState], "detected", "as the detection left it");
    same(
        unconfirmed[1].cells[kShiftInVideo], "no: less sure than a video takes", "an unsure shift is left out as that");
    same(unconfirmed[1].cells[kShiftForReview], "yes", "and is for review");
    same(unconfirmed[1].cells[kShiftPeriod], "", "a list without periods names none");
  }
  same(TimesLine(*of_unsure.second), "Times are game time.", "a list that names no archive shows game time");
  const std::vector<PlayerRow> unsure_rows = PlayerRows(*of_unsure.second);
  if (const PlayerRow* row = RowOf(unsure_rows, "home", "17"))
    same(row->cells[kPlayerLeftOut], "1 without a read, 1 unsure", "both reasons, each counted");

  // A list that carries no play: no candidate is said to hold none.
  const fs::path playless = NewGame(game.parent_path().parent_path(), "playless");
  shifts::ShiftList without_play = DetectedList("");
  without_play.play.reset();
  without_play.play_source.clear();
  without_play.periods.clear();
  SaveList(playless, without_play, "shifts-3");
  const auto no_play = ShiftRows(*ReadTwo(playless).second, {"home", "17"});
  expect(no_play.size() == 5, "the same player in a list without play");
  if (no_play.size() == 5) {
    same(no_play[3].cells[kShiftState], "candidate, shown by lineup alone", "a candidate in a list without play");
    same(no_play[4].cells[kShiftState], "candidate, shown by paths alone", "and the one that held no play");
  }
  const std::vector<PlayerRow> playless_rows = PlayerRows(*ReadTwo(playless).second);
  if (const PlayerRow* row = RowOf(playless_rows, "home", "17"))
    expect(
        row->cells[kPlayerInPlay].empty() && !row->cells[kPlayerOnIce].empty(),
        "a list without play has no time in play to show: " + row->cells[kPlayerInPlay]);
  // A player whom only a person's statement names: his one shift, and no candidate of the list to look for.
  Correct(playless, {Say(shifts::StatementKind::kOn, "home:9", 60, 70)}, without_play.clock);
  const auto stated = ShiftRows(*ReadTwo(playless).second, {"home", "9"});
  expect(stated.size() == 1 && !stated[0].candidate, "a player of the statements alone has his one shift");
  if (stated.size() == 1)
    same(stated[0].cells[kShiftState], "added", "which a person added");

  // His videos, the newest first: the review file, the video that holds everything, the first video.
  const std::vector<VideoRow> videos = VideosOf(snapshot, {"home", "17"});
  expect(videos.size() == 3, "home:17 has three videos");
  if (videos.size() == 3) {
    same(videos[0].file_name, "game-a-shifts-home-17-program_4k-3-review-v1.mp4", "the review file is the newest");
    same(videos[1].file_name, "game-a-shifts-home-17-program_4k-3-v2.mp4", "then his second video");
    same(videos[2].file_name, "game-a-shifts-home-17-program_4k-3-v1.mp4", "then his first");
    for (const VideoRow& video : videos) {
      const uint64_t bytes = fs::file_size(game / shifts::kVideoDirectory / video.file_name);
      expect(Has(video.text, video.file_name + ": "), "a video's line begins with its name: " + video.text);
      expect(Has(video.text, ", " + SizeText(bytes) + ", "), "and has its size: " + video.text);
    }
    expect(
        Has(videos[0].text, ": review file, ") && Has(videos[1].text, ": video, "),
        "a review file is told from a video");
    expect(Has(videos[2].text, ", out of date"), "an earlier version is out of date: " + videos[2].text);
  }
  const std::vector<VideoRow> before = VideosOf(*read.first, {"home", "17"});
  expect(
      before.size() == 3 && Has(before[0].text, ", checking"), "before the check each says that it is being checked");
  expect(VideosOf(snapshot, {"away", "12"}).empty(), "a player without a video has no line");
  // A video whose file somebody removed keeps its sidecar, and is said as that.
  fs::remove(game / shifts::kVideoDirectory / "game-a-shifts-home-17-program_4k-3-v1.mp4");
  const Two without = ReadTwo(game);
  const std::vector<VideoRow> left = VideosOf(*without.second, {"home", "17"});
  expect(left.size() == 3, "the sidecar still lists it");
  if (left.size() == 3)
    same(
        left[2].text, "game-a-shifts-home-17-program_4k-3-v1.mp4: video, the file is gone", "a video without its file");
}

// ---- Checks and warnings.

void Checks(const fs::path& game) {
  const Two read = ReadTwo(game);
  const Snapshot& snapshot = *read.second;
  const shifts::ShiftList& list = snapshot.shown->list;
  const shifts::EffectiveList& effective = snapshot.shown->effective;
  const std::vector<CheckGroup> groups = ChecksAndWarnings(snapshot);
  std::string headings;
  for (const CheckGroup& group : groups)
    headings += (headings.empty() ? "" : " | ") + group.heading;
  same(
      headings,
      "To check | Warnings of this list | What the scan noted | What was found of the roster | Time nobody is named "
      "for | For review",
      "the groups, in their order");
  const auto lines_of = [&](const std::string& heading) {
    for (const CheckGroup& group : groups)
      if (group.heading == heading)
        return group.lines;
    return std::vector<std::string>();
  };
  const auto has = [](const std::vector<std::string>& lines, const std::string& wanted) {
    for (const std::string& line : lines)
      if (line == wanted)
        return true;
    return false;
  };

  // A line a finding of the library's checks.
  const shifts::ListChecks checks =
      shifts::CheckList(list, effective, &snapshot.roster.roster, snapshot.settings.video, snapshot.settings.review);
  const std::vector<std::string> to_check = lines_of("To check");
  expect(
      to_check.size() ==
          (checks.asserted_archive.empty() ? 0 : 1) + (checks.roster_changed ? 1 : 0) + checks.without_shift.size() +
              checks.not_dressed_with_shift.size() + checks.not_on_roster.size() + checks.crowded.size() +
              checks.back_soon.size() + checks.long_shifts.size(),
      "one line a finding");
  expect(!checks.without_shift.empty() && !checks.back_soon.empty(), "the made-up game has findings of two kinds");
  expect(has(to_check, "home:8 is on the roster and has no shift."), "a dressed skater without a shift");
  expect(has(to_check, "home:22 is on the roster and has no shift."), "another");
  expect(has(to_check, "home:u1 is on the roster and has no shift."), "a player without a number");
  expect(has(to_check, "home:17: shifts 1 and 2 are 00:00:12.000 apart."), "a player back soon");
  expect(!has(to_check, "home:31 is on the roster and has no shift."), "a goalie is not asked for a shift");
  same(Cells(lines_of("Warnings of this list")), Cells(list.warnings), "the list's warnings as they are");

  // The scan's three numbers. The flag, a BF16 detector, is the list's to say once a list is shown.
  const std::vector<std::string> scan = lines_of("What the scan noted");
  expect(scan.size() == 3, "three notes of the scan");
  expect(
      has(scan,
          "The scanned archive gives 1.2 looks a second, fewer than 1.9: with half the looks a detection was measured "
          "to find fewer shifts right."),
      "few looks, with the baseline's bar");
  expect(
      has(scan,
          "The Program picture is turned by up to 2.5 degrees at moments of this recording: no reader was measured on "
          "a turned picture."),
      "a turned picture");
  expect(
      has(scan, "3 moments of the recording have no Program camera or no rotation: their tracked boxes were not read."),
      "moments without a place in the picture, in the form for many");

  const std::vector<std::string> roster = lines_of("What was found of the roster");
  expect(
      has(roster, "Home: number 40 was found worn and is not on the roster."), "a number found, in the form for one");
  expect(
      has(roster, "Home: number 9 is on the roster and was taken off for a number that was found."),
      "a number taken off");
  expect(
      has(roster, "Home: numbers 22, 8 are on the roster and were never read."),
      "numbers never read, in the form for many");
  expect(roster.size() == 3, "away's report has nothing to say");

  const std::vector<std::string> unnamed = lines_of("Time nobody is named for");
  expect(
      has(unnamed, "Home: nobody is named for 00:00:07.000 in 2 stretches, 17.5% of the play."), "home's unnamed time");
  expect(
      has(unnamed, "Away: nobody is named for 00:00:03.000 in 1 stretch, 7.5% of the play."),
      "away's, in the form for one");
  expect(
      has(unnamed,
          "A detection counts 5 skaters a side at all times: during a penalty one place of the short side is "
          "nobody's."),
      "what the count assumes");

  // How much is for review and how much is answered: the library's counts, and never the word reviewed.
  const size_t for_review = shifts::ShiftsToReview(effective, snapshot.settings.video, snapshot.settings.review).size();
  const auto candidates = shifts::CandidatesToReview(list, effective);
  size_t answered = 0, idle = 0;
  for (const shifts::EffectivePlayer& player : effective.players)
    for (const shifts::EffectiveShift& shift : player.shifts)
      answered += shifts::Answered(shift);
  for (const auto& candidate : candidates)
    idle += !candidate.in_play;
  const std::vector<std::string> review = lines_of("For review");
  expect(for_review == 1 && candidates.size() == 2 && idle == 1 && answered == 3, "the made-up game's counts");
  same(
      Cells(review),
      "1 shift is for review. | 2 candidates are open: what one decoder shows and the vote drops. | 1 open candidate "
      "has no play in it. | 3 shifts are answered: a person dropped, added, confirmed or lengthened them.",
      "the review's lines");
  for (const CheckGroup& group : groups)
    for (const std::string& line : group.lines)
      expect(!Has(line, "reviewed"), "no line says reviewed: " + line);

  // Crowded stretches, in a game made for them.
  const fs::path crowded_game = NewGame(game.parent_path().parent_path(), "crowded");
  shifts::ShiftList crowded = DetectedList("");
  crowded.players.clear();
  for (const char* number : {"1", "2", "3", "4", "5", "6"})
    crowded.players.push_back(Of("home", number, {{6, 20}}));
  crowded.players.push_back(Of("away", "9", {{0, 58}}));
  crowded.periods.clear();
  crowded.unnamed.clear();
  SaveList(crowded_game, crowded, "shifts-3");
  const Two of_crowded = ReadTwo(crowded_game);
  bool six = false;
  for (const CheckGroup& group : ChecksAndWarnings(*of_crowded.second))
    for (const std::string& line : group.lines)
      six = six ||
          line ==
              "Home: more than 5 skaters are named in 1 stretch of play, 00:00:14.000 in all; the longest "
              "runs from 00:00:06.000 to 00:00:20.000, and 6 are named at most.";
  expect(six, "six skaters named at once, in play, in the form for one");
  crowded.play.reset();
  crowded.play_source.clear();
  SaveList(crowded_game, crowded, "shifts-3");
  six = false;
  for (const CheckGroup& group : ChecksAndWarnings(*ReadTwo(crowded_game).second))
    for (const std::string& line : group.lines)
      six = six ||
          line ==
              "Home: more than 5 skaters are named in 1 stretch, 00:00:14.000 in all; the longest runs "
              "from 00:00:06.000 to 00:00:20.000, and 6 are named at most.";
  expect(six, "and without play the sentence names none");

  // The four checks that the games above have no finding of, in a game made for them: an archive that was
  // paired with its run on a person's word, a player the roster lists as not dressed who has a shift, a player
  // with a shift whom the roster does not list, and a stay of `shifts.review.long_shift_seconds`.
  const fs::path findings_game = NewGame(game.parent_path().parent_path(), "findings");
  SetRoster(findings_game, "4,x6", "", "home");
  shifts::ShiftList findings = DetectedList("");
  findings.source.archive->pairing = "asserted";
  findings.players = {Of("home", "4", {{100, 400}}), Of("home", "6", {{6, 20}}), Of("home", "7", {{30, 40}})};
  findings.periods.clear();
  findings.unnamed.clear();
  SaveList(findings_game, findings, "shifts-3");
  const Two of_findings = ReadTwo(findings_game);
  expect(of_findings.second->shown.has_value(), "the game of the four findings shows its list");
  if (of_findings.second->shown) {
    const Snapshot& found = *of_findings.second;
    const shifts::ListChecks four = shifts::CheckList(
        found.shown->list, found.shown->effective, &found.roster.roster, found.settings.video, found.settings.review);
    expect(
        four.asserted_archive == kArchive4k && !four.roster_changed && four.without_shift.empty() &&
            four.not_dressed_with_shift.size() == 1 && four.not_on_roster.size() == 1 && four.crowded.empty() &&
            four.back_soon.empty() && four.long_shifts.size() == 1,
        "the library finds the four, one of each, and nothing of the other four");
    expect(found.settings.review.long_shift_ms == 300'000, "the stay is as long as the baseline's long shift");
    std::vector<std::string> said;
    for (const CheckGroup& group : ChecksAndWarnings(found))
      if (group.heading == "To check")
        said = group.lines;
    same(
        Cells(said),
        std::string("The archive ") + kArchive4k +
            " was taken for this recording's on a person's word, not by its name. | home:6 is on the roster as not "
            "dressed and has a shift. | home:7 has a shift and is not on the roster. | home:4: shift 1 lasts "
            "00:05:00.000.",
        "a line for each of the four, in the checks' order");
    NoPlaceLeft(found, "the game of the four findings");
  }

  // Under an imported list the scan's notes are of another thing than the list, and are not shown.
  SaveList(game, ImportedList(), "imported-first");
  const Two of_import = ReadTwo(game, WithList(snapshot, {}, "imported-first"));
  same(of_import.second->list_name, "imported-first", "the import is shown");
  for (const CheckGroup& group : ChecksAndWarnings(*of_import.second))
    expect(group.heading != "What the scan noted", "the scan's notes stay with the run's own list");
  fs::remove(shifts::ListPath(game, "imported-first"));
}

// ---- The settings are the baseline's alone; a read that is stopped; a game that cannot be read.

void SettingsAndStops(const fs::path& scratch, const fs::path& game) {
  // An overlay of the user's and a game's own settings name other values: neither reaches the dialog.
  const fs::path home = scratch / "home";
  fs::create_directories(home / ".hstream");
  Spit(home / ".hstream" / "hstream.yaml", "shifts:\n  video:\n    minimum_confidence: 0.99\n");
  fs::create_directories(home / ".config" / "hstream-ui");
  Spit(home / ".config" / "hstream-ui" / "defaults.yaml", "shifts:\n  video:\n    minimum_confidence: 0.98\n");
  Spit(
      game / "_hockeymon" / "config.yaml",
      "shifts:\n  video:\n    minimum_confidence: 0.97\n  review:\n    below: 0.1\n");
  ::setenv("HOME", home.c_str(), 1);
  ::setenv("XDG_CONFIG_HOME", (home / ".config").c_str(), 1);
  const shifts::ShiftSettings baseline = Settings();
  const Two read = ReadTwo(game);
  expect(
      read.second->settings.video.minimum_confidence == baseline.video.minimum_confidence &&
          baseline.video.minimum_confidence == 0.5 && read.second->settings.review.below == baseline.review.below &&
          baseline.review.below == 0.8,
      "the settings are the baseline's, whatever an overlay or the game says");
  expect(
      read.second->scan_routes == std::vector<std::string>({"program_4k", "program"}) &&
          read.second->scan_warn_below_looks_per_second == 1.9,
      "and so is what is read of the scan's");
  fs::remove(game / "_hockeymon" / "config.yaml");

  // A read that is stopped before its first document delivers nothing; one that is stopped after its first
  // delivery makes no second.
  size_t delivered = 0;
  ReadGame(game, {}, [&](std::shared_ptr<const Snapshot>) { ++delivered; }, [] { return true; });
  expect(delivered == 0, "a read that is stopped at once delivers nothing");
  ReadGame(game, {}, [&](std::shared_ptr<const Snapshot>) { ++delivered; }, [&] { return delivered > 0; });
  expect(delivered == 1, "a read that is stopped after its first delivery makes no second");
  // The same of a game that shows no list. No video of it is checked, and a read looks for a stop before
  // each video it checks: what keeps this second delivery back is the look before that delivery alone.
  const fs::path listless = NewGame(scratch, "stopped-without-a-list");
  delivered = 0;
  ReadGame(listless, {}, [&](std::shared_ptr<const Snapshot>) { ++delivered; }, [&] { return delivered > 0; });
  expect(delivered == 1, "a read of a game without a list that is stopped after its first delivery makes no second");
  // A stop that comes behind the last document and before the first delivery. A read asks whether to stop
  // five times between its documents and a sixth time with everything read, just before it delivers: the
  // number is held here, so that the stop below is known to begin at that sixth question. A look that is
  // added to the documents or taken from them moves the number, and this case with it.
  constexpr size_t kAskedBeforeItDelivers = 6;
  size_t asked = 0, asked_before_first = 0;
  delivered = 0;
  ReadGame(
      game,
      {},
      [&](std::shared_ptr<const Snapshot>) {
        if (delivered++ == 0)
          asked_before_first = asked;
      },
      [&] {
        ++asked;
        return false;
      });
  expect(
      delivered == 2 && asked_before_first == kAskedBeforeItDelivers,
      "a read asks six times whether to stop before it delivers: " + std::to_string(asked_before_first));
  asked = 0;
  delivered = 0;
  ReadGame(
      game,
      {},
      [&](std::shared_ptr<const Snapshot>) { ++delivered; },
      [&] { return ++asked >= kAskedBeforeItDelivers; });
  expect(delivered == 0, "a read that is stopped with everything read and nothing delivered delivers nothing");
  // The second delivery shares nothing that the first one's reader could change: its log is its own.
  expect(read.first->log != read.second->log && !read.second->log.empty(), "each delivery has its own lines");

  // A directory without a name of its own has no game id: the sixth answer, and the reason in the log.
  const Two nameless = ReadTwo("/");
  const StateLine line = StateOf(*nameless.second);
  expect(line.state == GameState::kUnreadable, "a game whose id cannot be read cannot be shown");
  same(line.text, "This game's shifts cannot be shown. The log says why.", "with the way to the reason");
  expect(
      nameless.first->log.size() == 1 && nameless.first->log[0] == nameless.first->fault &&
          !nameless.first->fault.empty() && nameless.second->log.empty(),
      "and the reason, once");
  expect(PlayerRows(*nameless.second).empty() && ChecksAndWarnings(*nameless.second).empty(), "nothing else is shown");
}

// ---- A baseline the scan's settings do not resolve from: the sixth answer, and in the log the library's
// sentence with the baseline it was read from.

void BaselineWithoutAKey(const fs::path& scratch, const fs::path& game) {
  const auto bundled = hm::baseline_config::load();
  expect(bundled.ok(), "the bundled baseline loads");
  if (!bundled.ok())
    return;
  std::string text;
  {
    std::ifstream in(bundled->path, std::ios::binary);
    text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
  // The bundled baseline with one key of `shifts.scan` under another name.
  const std::string key = "warn_below_looks_per_second:";
  const size_t at = text.find(key);
  expect(at != std::string::npos && text.find(key, at + 1) == std::string::npos, "the baseline names the key once");
  if (at == std::string::npos)
    return;
  text.replace(at, key.size(), "warn_below_looks_a_second:");
  const fs::path root = scratch / "baseline-without-a-key";
  fs::create_directories(root);
  Spit(root / "baseline.yaml", text);
  const char* set = std::getenv("HM_CONFIG_ROOT");
  const std::string before = set ? set : "";
  ::setenv("HM_CONFIG_ROOT", root.c_str(), 1);
  const Two read = ReadTwo(game);
  if (set)
    ::setenv("HM_CONFIG_ROOT", before.c_str(), 1);
  else
    ::unsetenv("HM_CONFIG_ROOT");

  const StateLine line = StateOf(*read.second);
  expect(line.state == GameState::kUnreadable, "a game whose settings cannot be read cannot be shown");
  same(line.text, "This game's shifts cannot be shown. The log says why.", "with the way to the reason");
  const std::string& fault = read.first->fault;
  const std::string ending = " (the baseline is " + (root / "baseline.yaml").string() + ")";
  expect(
      read.first->log.size() == 1 && read.first->log[0] == fault && read.second->log.empty(),
      "the reason is said once");
  expect(
      Has(fault, "shifts.scan.warn_below_looks_per_second") && fault.size() > ending.size() &&
          fault.compare(fault.size() - ending.size(), ending.size(), ending) == 0,
      "the reason is the library's sentence of the key, and then which baseline was read: " + fault);
  NoPlaceLeft(*read.first, "a game whose settings cannot be read");
}

// ---- A read changes nothing: every entry of a game's directory, and of the directory it stands in, is after
// a read what it was before it.

void ChangesNothing(const fs::path& scratch) {
  // Reads the game and answers the read's second delivery; fails for every entry that is not as it was.
  const auto unchanged = [&](const fs::path& game, const Choice& choice, const std::string& what) {
    const fs::path root = game.parent_path();
    PastItsWrites(scratch);
    const auto before = Tree(root);
    const Two read = ReadTwo(game, choice);
    const auto after = Tree(root);
    expect(before.count(".") == 1 && before.count(kGameId) == 1, what + ": the listing holds the game's directory");
    for (const std::string& difference : Differences(before, after))
      expect(false, what + ": a read changed the game: " + difference);
    return read.second;
  };

  // The game with everything and an import beside its detection: nothing chosen, an archive named, its
  // recording picked, and the import picked. The first of the four is held to have checked its videos, which
  // opens the archive they were cut from.
  const fs::path full = FullGame(scratch, "unchanged");
  SaveList(full, ImportedList(), "imported-first");
  const auto of_full = unchanged(full, {}, "the full game");
  expect(
      StateOf(*of_full).state == GameState::kList && of_full->list_name == "shifts-3" && !of_full->log.empty() &&
          of_full->log.back() == "Checked whether 4 videos are the ones a cut would write now.",
      "the read of the full game shows its list and has checked its videos");
  expect(of_full->video_folder && of_full->videos.videos.size() == 5, "the game has its five videos");
  Choice named;
  named.archive = kArchive4k;
  same(unchanged(full, named, "the full game with an archive named")->asked.archive, kArchive4k, "an archive is named");
  const auto of_recording = unchanged(full, WithRecording({}, kDatabase3, "run-three"), "the full game's recording");
  expect(of_recording->recording == 0 && of_recording->asked.database == kDatabase3, "a recording is picked");
  Choice import;
  import.list = "imported-first";
  same(unchanged(full, import, "the full game's import")->list_name, "imported-first", "the import is shown");

  // A game in each of the four states it has before it has a list.
  const fs::path game = NewGame(scratch, "unchanged-states");
  expect(StateOf(*unchanged(game, {}, "a game without a recording")).state == GameState::kNoRun, "no run");
  AddRecording(game, 3, "run-three");
  AddArchive(game, kArchive4k);
  expect(StateOf(*unchanged(game, {}, "a game without evidence")).state == GameState::kNoEvidence, "no evidence");
  AddEvidence(game, "shifts-3.evidence", {{shifts::evidence_key::kLooksPerSecond, "1.2"}});
  expect(StateOf(*unchanged(game, {}, "a game without a roster")).state == GameState::kNoRoster, "no roster");
  SetRoster(game, "4,17", "5,12", "home");
  expect(StateOf(*unchanged(game, {}, "a game without a list")).state == GameState::kNoList, "no list");

  // The listing would tell. A file written over with the bytes it has keeps its size, its inode and its
  // hash, and only its two times move: that is the least a write changes, and it is one line.
  const fs::path roster = shifts::RosterPath(game);
  PastItsWrites(scratch);
  const auto before = Tree(game.parent_path());
  std::string bytes;
  {
    std::ifstream in(roster, std::ios::binary);
    bytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
  {
    std::fstream over(roster, std::ios::binary | std::ios::in | std::ios::out);
    over.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  const std::vector<std::string> told = Differences(before, Tree(game.parent_path()));
  expect(
      !bytes.empty() && told.size() == 1 && Has(told[0], roster.filename().string() + " was file "),
      "the listing tells a file that was written over with its own bytes: " +
          (told.empty() ? std::string("nothing") : told[0]));
}

// ---- Snapshots made by hand: what no read delivers, and what is said of it all the same.

void HandMade() {
  const std::string no_recording =
      "This game has no recording that shifts can be detected in: a detection needs the telemetry database of a "
      "completed run. Play the game with DriveGPT database on.";
  // Evidence whose run is not known: nothing is said of a run nobody can name.
  Snapshot evidence;
  evidence.evidence_name = "shifts-3.evidence";
  const StateLine of_evidence = StateOf(evidence);
  expect(of_evidence.state == GameState::kNoRun, "evidence without its run is no state of a run");
  same(of_evidence.text, no_recording, "and the game is said to have no recording");

  // A recording whose database names no run has nothing a scan takes, whatever archives stand with it.
  Snapshot unnamed;
  unnamed.recordings.emplace_back();
  unnamed.recordings[0].scan_archives = {kArchive4k};
  unnamed.recording = 0;
  const StateLine with_archive = StateOf(unnamed);
  expect(with_archive.state == GameState::kNoRun, "a recording without a run is none a scan takes");
  same(with_archive.text, no_recording, "with an archive beside it");
  unnamed.recordings[0].scan_archives.clear();
  same(StateOf(unnamed).text, no_recording, "and without one");
}

} // namespace

int main() {
  const fs::path scratch = Scratch("shift-videos-model");
  Sentences();
  HandMade();
  States(scratch);
  Imports(scratch);
  Selectors(scratch);
  const fs::path game = FullGame(scratch);
  Players(game);
  Shifts(game);
  // The game's corrections were made on its own list's clock: a second game for what follows keeps the
  // first as the tests above left it.
  const fs::path second = FullGame(scratch, "full-again");
  Checks(second);
  SettingsAndStops(scratch, second);
  BaselineWithoutAKey(scratch, second);
  ChangesNothing(scratch);
  std::error_code error;
  fs::remove_all(scratch, error);
  if (ok)
    std::cout << "shift_videos_model_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
