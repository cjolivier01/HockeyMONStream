// The gate an epoch's command waits at on AMD (EpochGate.h): which lines of the launch's input give the
// stitcher an epoch, form by form, as the application's handler reads them, and which give none; the gate,
// which hands on every byte but the end of an epoch's command, keeps that end while the run says a frame has
// its mask still to read, hands it on when the run says none has, and at the run's deadline with its line;
// the input as the application reads it, a byte at a time, whatever the pieces it is handed on in (a command
// ends at a line feed or at a carriage return, a line longer than any command is cut without its end); and
// the application's own text of what the recognizer and the gate were written against, read from
// PipelineApp.cpp and RuntimePropertyAllowlist.h: the three parsers, the list of live properties, the
// Pipeline tab's rule for a property it may set, the handler's order, the reading of a command's line, and
// the poll that asks the seam for a byte at every tick. No graph and no GPU.
// docs/gpu-backend-one-application-plan.md, unit 30p.
#include <glib.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/EpochGate.h"

namespace {
using hm::application::amd::epoch::Answer;
using hm::application::amd::epoch::Gate;
using hm::application::amd::epoch::GivesTheStitcherAnEpoch;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// An epoch as the desktop writes one: the angle, the authorization, the corners.
const char kValue[] = "2:u315:0,0,0,0,0,0,0,0";

std::string Base64(const std::string& text) {
  gchar* encoded = g_base64_encode(reinterpret_cast<const guchar*>(text.data()), text.size());
  const std::string token = encoded;
  g_free(encoded);
  return token;
}

// The Pipeline tab's set of `property` to the epoch's value at the stitcher's place in the graph.
std::string Inspected(const std::string& property) {
  return "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " " + Base64(property) + " " +
      Base64(kValue) + "\n";
}

// The forms that give the stitcher an epoch.
void TestTheFormsThatGiveAnEpoch() {
  const std::string epoch = std::string("hmstitcher0 stitched-output-epoch=") + kValue;
  const std::pair<const char*, std::string> rows[] = {
      // The two forms that set the property today, as the desktop and a test write them.
      {"the single form", "@set-property " + epoch + "\n"},
      {"the group form with one assignment", "@set-properties " + epoch + "\n"},
      {"the group form, the epoch last, as the desktop writes it",
       "@set-properties dsplaytracker0 fixed-edge-rotation-angle-left=1.5;dsplaytracker0 "
       "fixed-edge-rotation-angle-right=1.5;" +
           epoch + "\n"},
      {"the group form, the epoch first", "@set-properties " + epoch + ";hmstitcher0 exposure=1\n"},
      {"the group form, the epoch between two",
       "@set-properties hmstitcher0 shadow-lift=2;" + epoch + ";hmstitcher0 exposure=1\n"},
      // The handler's own blanks: around the command, between the element and the property, around the
      // property and the value, around a group's assignments.
      {"blanks and tabs where the handler trims them",
       std::string("@ \t set-property \t hmstitcher0 \t  stitched-output-epoch \t= ") + kValue + " \t\n"},
      {"blanks around a group's assignments",
       "@set-properties\thmstitcher0 exposure=1 ;\t " + epoch + " ; hmstitcher0 shadow-lift=2\n"},
      {"a tab behind the command's word", "@set-property\t" + epoch + "\n"},
      // A command ends at a carriage return as at a line feed, and keys may stand before its `@`.
      {"a carriage return before the line's end", "@set-property " + epoch + "\r\n"},
      {"a key before the command", "h@set-property " + epoch + "\n"},
      {"a second command of the line, behind a carriage return", "@seek 1 2\r@set-properties " + epoch + "\n"},
      {"a line without its end", "@set-property " + epoch},
      // An epoch whose value is empty or odd is the stitcher's to refuse: the line still names the property.
      {"an empty value", "@set-property hmstitcher0 stitched-output-epoch=\n"},
      {"a value with a `=` in it", "@set-property hmstitcher0 stitched-output-epoch=a=b\n"},
      // More than sets it today: the spellings GObject finds the property by, which the application's list
      // of live properties refuses, and the Pipeline tab's form, which refuses a text property.
      {"an underscore for the first hyphen",
       "@set-property hmstitcher0 stitched_output-epoch=" + std::string(kValue) + "\n"},
      {"an underscore for the second hyphen",
       "@set-property hmstitcher0 stitched-output_epoch=" + std::string(kValue) + "\n"},
      {"underscores for both", "@set-properties hmstitcher0 stitched_output_epoch=" + std::string(kValue) + "\n"},
      {"the Pipeline tab's form", Inspected("stitched-output-epoch")},
      {"the Pipeline tab's form with underscores", Inspected("stitched_output_epoch")},
      // More than the application reads: the seam does not know at which `@` the application began its
      // command, so every `@` since the last line's end is asked as a command's beginning.
      {"two `@`: the second could begin the command", "@@set-property " + epoch + "\n"},
      {"an `@` in another command's value", "@set-property hmstitcher0 exposure=1@set-property " + epoch + "\n"},
      {"an `@` behind a command that is too long, which the application reads as keys from there",
       "@" + std::string(5000, 'x') + "@set-property " + epoch + "\n"},
      // A command ends at a carriage return as at a line feed: in the middle of a line, and with no line
      // feed behind it.
      {"a command that a carriage return ends, with more of the line behind it", "@set-property " + epoch + "\rq"},
      {"a command that a carriage return ends, and nothing behind it", "@set-property " + epoch + "\r"},
      {"carriage returns as keys before the command", std::string(4090, '\r') + "@set-property " + epoch + "\n"},
      // The longest command the application takes: 4,096 bytes behind its `@`.
      {"a command of 4,096 bytes",
       "@set-property " + epoch + std::string(4096 - std::string("set-property " + epoch).size(), ' ') + "\n"},
  };
  for (const auto& [what, line] : rows)
    Expect(GivesTheStitcherAnEpoch(line), std::string("gives the stitcher an epoch: ") + what);
}

// The lines that give it none: they are handed on as without the gate.
void TestTheLinesThatGiveNone() {
  const std::string epoch = std::string("hmstitcher0 stitched-output-epoch=") + kValue;
  const std::pair<const char*, std::string> rows[] = {
      {"nothing", ""},
      {"an empty line", "\n"},
      {"a key", "q\n"},
      {"a pause", "@process-pause 3\n"},
      {"a seek", "@seek 60000000000 4\n"},
      {"the stitcher's exposure", "@set-property hmstitcher0 exposure=1.25\n"},
      {"the stitcher's tone, the group form", "@set-properties hmstitcher0 shadow-lift=2;hmstitcher0 exposure=1\n"},
      // Another element's property of the same name is not the stitcher's epoch.
      {"the cropper's property of that name",
       "@set-property playcropper0 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"an element whose name only begins as the stitcher's",
       "@set-property hmstitcher01 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"the stitcher's name in another case",
       "@set-property HMSTITCHER0 stitched-output-epoch=" + std::string(kValue) + "\n"},
      {"a property whose name only begins as the epoch's",
       "@set-property hmstitcher0 stitched-output-epochs=" + std::string(kValue) + "\n"},
      // The words in a value are no assignment.
      {"the words in another property's value",
       "@set-property dsplaytracker0 runtime-tuning-config-file=/tmp/" + epoch + "\n"},
      // What the handler does not read as the command, it does not act on.
      {"no `@` before the command", "set-property " + epoch + "\n"},
      // A line's end between the `@` and the command: the `@` began a command that ended there.
      {"a carriage return between the `@` and the command's word", "@\rset-property " + epoch + "\n"},
      {"a line feed inside the command's word", "@set-pro\nperty " + epoch + "\n"},
      // A command that is longer than the application takes is dropped, and is no command.
      {"a command of 4,097 bytes",
       "@set-property " + epoch + std::string(4097 - std::string("set-property " + epoch).size(), ' ') + "\n"},
      {"a word that only begins as the command's", "@set-property-now " + epoch + "\n"},
      {"the group's word run into another", "@set-propertiesx " + epoch + "\n"},
      {"the command's word alone", "@set-property\n"},
      {"no assignment", "@set-property hmstitcher0\n"},
      {"no property before the `=`", "@set-property hmstitcher0 =" + std::string(kValue) + "\n"},
      {"no `=`", "@set-property hmstitcher0 stitched-output-epoch\n"},
      // The group form is read whole or not at all: one assignment that does not read makes it no command.
      {"a group with an assignment that does not read", "@set-properties " + epoch + ";exposure\n"},
      {"a group that ends in a `;`", "@set-properties " + epoch + ";\n"},
      {"a group of nothing", "@set-properties\n"},
      // The Pipeline tab's other commands, its set of another property, and sets of other lengths.
      {"the Pipeline tab's graph", "@inspect-pipeline 7 0 1\n"},
      {"the Pipeline tab's set of another property", Inspected("exposure")},
      {"the Pipeline tab's set with a word too few",
       "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " " + Base64("stitched-output-epoch") +
           "\n"},
      {"the Pipeline tab's set with a word too many",
       Inspected("stitched-output-epoch").substr(0, Inspected("stitched-output-epoch").size() - 1) + " more\n"},
      {"the Pipeline tab's set with a property that is no base64",
       "@inspect-set-property 7 0 1 0 " + Base64("hmstitcher_bin/hmstitcher0") + " stitched-output-epoch " +
           Base64(kValue) + "\n"},
      // A line longer than any command is handed on as it stands.
      {"a line of five thousand bytes", std::string(5000, 'x')},
      {"a line of five thousand bytes with its end", std::string(5000, 'x') + "\n"},
      {"a command of five thousand bytes", "@" + std::string(5000, 'x') + "\n"},
  };
  for (const auto& [what, line] : rows)
    Expect(!GivesTheStitcherAnEpoch(line), std::string("gives the stitcher no epoch: ") + what);
}

// A run the gate asks: what it answers, the clock, and what was said.
struct Run {
  Answer answer;
  int64_t now_us = 1000;
  int asked = 0;
  std::vector<std::string> said;
  Gate::Run ForTheGate() {
    return {
        [this] {
          ++asked;
          return answer;
        },
        [this] { return now_us; },
        [this](const std::string& line) { said.push_back(line); }};
  }
};

const char kEpochText[] = "@set-properties hmstitcher0 stitched-output-epoch=2:u315:0,0,0,0,0,0,0,0";
const char kEpochLine[] = "@set-properties hmstitcher0 stitched-output-epoch=2:u315:0,0,0,0,0,0,0,0\n";

// The input's seam as the gate sees it: the bytes that wait, handed on in their order, each asked of the
// gate before it is (TakeCommandByte, Startup.cpp).
struct Seam {
  explicit Seam(Gate* gate) : gate(gate) {}
  void Write(const std::string& bytes) {
    waiting += bytes;
  }
  // One poll of the application's: every byte the gate hands on now.
  std::string Poll() {
    std::string handed;
    while (at < waiting.size() && gate->HandsOn(waiting[at]))
      handed.push_back(waiting[at++]);
    taken += handed;
    return handed;
  }
  Gate* gate;
  std::string waiting, taken;
  size_t at = 0;
};

// The commands the application ends, handed `taken` a byte at a time: keys to an `@`, a command to the next
// line feed or carriage return, 4,096 bytes of a command at most (event_thread_func and
// read_runtime_command_line, whose text is held below).
std::vector<std::string> AsTheApplicationReads(const std::string& taken) {
  std::vector<std::string> commands;
  std::string buffer;
  bool active = false;
  for (const char c : taken) {
    if (!active) {
      if (c == '@') {
        active = true;
        buffer.clear();
      }
      continue;
    }
    if (c == '\n' || c == '\r') {
      commands.push_back(buffer);
      buffer.clear();
      active = false;
      continue;
    }
    if (buffer.size() >= 4096) {
      buffer.clear();
      active = false;
      continue;
    }
    buffer.push_back(c);
  }
  return commands;
}

// Whether the application, handed `taken`, has ended a command that gives the stitcher an epoch.
bool TheApplicationHasAnEpoch(const std::string& taken) {
  for (const std::string& command : AsTheApplicationReads(taken))
    if (GivesTheStitcherAnEpoch("@" + command + "\n"))
      return true;
  return false;
}

void TestTheGate() {
  {
    // A line that gives no epoch is handed on whatever the run says, and the run is not asked.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    for (const char* line : {"q\n", "@seek 1 2\n", "@set-property hmstitcher0 exposure=1\n", "\n", "\r\n"}) {
      seam.Write(line);
      Expect(seam.Poll() == line, std::string("a line that gives no epoch is handed on: ") + line);
    }
    Expect(run.asked == 0 && run.said.empty(), "and the run is asked nothing for it");
  }
  {
    // An epoch's command with no frame unread: handed on at once, its end with it.
    Run run;
    run.answer = {false, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    seam.Write(kEpochLine);
    Expect(seam.Poll() == kEpochLine, "an epoch's command is handed on where no frame has its mask to read");
    Expect(run.asked == 1 && run.said.empty(), "the run is asked once, at the command's end, and nothing is said");
  }
  {
    // Kept while a frame is unread, however often it is asked about; handed on when none is. What is kept
    // is the command's end: the application has the command's text and no command.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    seam.Write(std::string(kEpochLine) + "q\n");
    Expect(seam.Poll() == kEpochText, "the text of an epoch's command is handed on, and its end is kept");
    Expect(run.asked == 1, "the run is asked at the command's end");
    run.now_us += 40000;
    for (int tick = 1; tick < 50; ++tick) {
      Expect(seam.Poll().empty(), "the end of an epoch's command is kept while a frame has its mask to read");
      run.now_us += 40000;
    }
    Expect(run.asked == 50, "the run is asked at every tick");
    Expect(!TheApplicationHasAnEpoch(seam.taken), "and the application has ended no command meanwhile");
    run.answer.unread = false;
    Expect(seam.Poll() == "\nq\n", "the end is handed on when the frame has read, and the line behind it after it");
    Expect(TheApplicationHasAnEpoch(seam.taken), "so the application has the epoch's command now");
    Expect(run.said.empty(), "with nothing said: the deadline was not met");
    // The next epoch's command begins a wait of its own.
    run.answer.unread = true;
    run.now_us += 29000000;
    seam.Write(kEpochLine);
    Expect(seam.Poll() == kEpochText, "the next epoch's command is kept for its own frame");
    run.now_us += 29000000;
    Expect(
        seam.Poll().empty(), "and its wait began when its end was first asked about, not with the command before it");
    run.now_us += 1000000;
    Expect(seam.Poll() == "\n", "until the deadline, counted from then");
    Expect(run.said.size() == 1, "and the deadline's line is said once");
  }
  {
    // The deadline: the operation's time, counted from the first time the command's end is asked about.
    Run run;
    run.answer = {true, 2000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    seam.Write(kEpochLine);
    Expect(seam.Poll() == kEpochText, "kept at first");
    run.now_us += 1999999;
    Expect(seam.Poll().empty(), "kept a microsecond short of the deadline");
    Expect(run.said.empty(), "nothing is said before the deadline");
    run.now_us += 1;
    Expect(seam.Poll() == "\n", "handed on at the deadline");
    Expect(
        run.said.size() == 1 &&
            run.said[0] ==
                "The AMD application gives its stitcher an epoch that waited 2000 ms for a frame to read its rink "
                "mask, at the operation's deadline (runtime.amd.operation_timeout_ms)",
        "with its one line: " + (run.said.empty() ? std::string("(nothing)") : run.said[0]));
    Expect(
        run.said.size() == 1 && Gate::HandedOnAtTheDeadline(2000) == run.said[0], "which is the gate's own sentence");
  }
  {
    // A run that says no deadline keeps nothing: nothing waits without an end.
    Run run;
    run.answer = {true, 0};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    seam.Write(kEpochLine);
    Expect(seam.Poll() == kEpochLine, "a run that names no deadline keeps no command");
    Expect(run.said.empty(), "and says nothing");
  }
  {
    // A gate with nothing to ask hands every byte on.
    Gate gate({});
    Seam seam(&gate);
    seam.Write(kEpochLine);
    Expect(seam.Poll() == kEpochLine, "a gate that is given no run hands an epoch's command on");
  }
}

// A long stream of what the launch's input holds beside an epoch's command: keys, commands, lines longer than
// any command, both line ends, bytes above 127. (amd_playing_sides_test hands the same through the seam
// itself.)
std::string AMixedStreamWithNoEpoch() {
  std::string high;
  for (int byte = 128; byte < 256; ++byte)
    high.push_back(static_cast<char>(byte));
  std::string stream;
  // Keys, a line each and several on a line, with each line end.
  stream += "h\np\nr\nhprz\r\n";
  // Commands that give no epoch, ended by a line feed, by a carriage return and by both.
  stream += "@seek 60000000000 4\n@process-pause 3\r@process-resume 3\r\n";
  stream += "@set-property hmstitcher0 exposure=1.25\n";
  stream += "@set-properties hmstitcher0 shadow-lift=2;hmstitcher0 exposure=1\r";
  stream += "@inspect-pipeline 7 0 1\n";
  // What is nearly an epoch's command: another element's property, another property, no `@`.
  stream += "@set-property playcropper0 stitched-output-epoch=1\n";
  stream += "@set-property hmstitcher0 stitched-output-epochs=1\n";
  stream += "set-property hmstitcher0 stitched-output-epoch=1\n";
  // A line and a command longer than any command, and a line of carriage returns and keys that the seam cuts.
  stream += std::string(5000, 'x') + "\n";
  stream += "@" + std::string(5000, 'y') + "\r\n";
  stream += std::string(3000, '\r') + std::string(3000, 'k') + "\n";
  // Bytes above 127: a line of them, a command that holds some, and commands of them with `@` behind.
  stream += high + "\n";
  stream += "@set-property hmstitcher0 expos" + high.substr(0, 16) + "re=1\r\n";
  for (int round = 0; round < 40; ++round)
    stream += "@" + high + std::string(round * 7 % 90, '@') + (round % 3 == 0 ? "\r" : round % 3 == 1 ? "\n" : "\r\n");
  stream += "q\n";
  return stream;
}

// The input as the application reads it, whatever the pieces it is handed on in. The seam hands a line on at
// its line feed, and a line longer than any command at 4,097 bytes without its end; the application ends a
// command at a carriage return too, and joins what it is handed. So an epoch's command can end in the middle
// of a piece, or begin in one piece and end in the next: its end is kept wherever it stands.
void TestTheInputAsTheApplicationReadsIt() {
  const std::string set = std::string(kEpochText);
  struct Row {
    const char* what;
    std::string input;
    // What is handed on while a frame is unread, and what then.
    std::string while_unread, then;
  };
  const Row rows[] = {
      // A review's two lines (pull request 885): the seam cuts each at 4,097 bytes, inside the epoch's
      // command, and no piece of either holds that command whole.
      {"a command of 4,080 bytes, a carriage return, then the epoch's command",
       "@" + std::string(4080, 'x') + "\r" + set + "\n",
       "@" + std::string(4080, 'x') + "\r" + set,
       "\n"},
      {"4,090 carriage returns as keys, then the epoch's command: the seam's cut stands in the command's word",
       std::string(4090, '\r') + set + "\n",
       std::string(4090, '\r') + set,
       "\n"},
      {"the seam's cut behind the command's `@`",
       std::string(4096, '\r') + set + "\n",
       std::string(4096, '\r') + set,
       "\n"},
      {"the seam's cut before the command's end",
       std::string(4097 - set.size(), '\r') + set + "\n",
       std::string(4097 - set.size(), '\r') + set,
       "\n"},
      // A carriage return alone ends a command: what stands behind it on the line waits with it.
      {"a carriage return as the command's end, and a stop behind it on the line", set + "\rq\n", set, "\rq\n"},
      {"a carriage return as the command's end, in a line the seam cuts behind it",
       set + "\r" + std::string(5000, 'x') + "\n",
       set,
       "\r" + std::string(5000, 'x') + "\n"},
      // What stands before the command on its line is handed on: keys, and a command that gives no epoch.
      {"keys before the command", "hh" + set + "\n", "hh" + set, "\n"},
      {"a command that gives no epoch before it, ended by a carriage return",
       "@seek 1 2\r" + set + "\n",
       "@seek 1 2\r" + set,
       "\n"},
      // Behind a command that is too long the application reads keys again, and an `@` begins a command.
      {"the epoch's command behind one that is too long",
       "@" + std::string(5000, 'x') + set + "\n",
       "@" + std::string(5000, 'x') + set,
       "\n"},
  };
  for (const Row& row : rows) {
    const std::string what = std::string("the input as the application reads it: ") + row.what;
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    seam.Write(row.input);
    std::string handed;
    for (int poll = 0; poll < 4; ++poll) {
      handed += seam.Poll();
      run.now_us += 40000;
    }
    Expect(handed == row.while_unread, what + ": what is handed on while a frame is unread");
    Expect(!TheApplicationHasAnEpoch(handed), what + ": the application has ended no epoch's command");
    Expect(run.asked == 4, what + ": the run is asked once a poll, at the command's end");
    run.answer.unread = false;
    Expect(seam.Poll() == row.then, what + ": the end is handed on when the frame has read, and what stood behind it");
    Expect(seam.taken == row.input, what + ": every byte was handed on, in its order");
    Expect(TheApplicationHasAnEpoch(seam.taken), what + ": and the application has the epoch's command");
    Expect(run.said.empty(), what + ": nothing is said");
  }
  {
    // Two epochs' commands on one line: each end is asked about by itself, so the run's answer for the second
    // is the one of the moment the application would read it, and not the first's.
    const std::string what = "two epochs' commands on one line";
    int asked = 0;
    bool unread = true;
    Gate gate(
        {[&] {
           ++asked;
           return Answer{asked > 1 && unread, 30000000};
         },
         [] { return int64_t{1000}; },
         [](const std::string&) {}});
    Seam seam(&gate);
    seam.Write(set + "\r" + set + "\n");
    Expect(
        seam.Poll() == set + "\r" + set,
        what + ": the first is handed on with its end, where no frame is unread; the second's end is kept");
    Expect(asked == 2, what + ": the run was asked at each command's end");
    Expect(AsTheApplicationReads(seam.taken).size() == 1, what + ": the application has ended one command");
    unread = false;
    Expect(seam.Poll() == "\n", what + ": the second's end is handed on when its frame has read");
    Expect(AsTheApplicationReads(seam.taken).size() == 2, what + ": the application has ended both");
  }
  {
    // A long mixed stream with no epoch's command, while the run says a frame is unread: handed on byte for
    // byte, and the gate keeps nothing and asks the run nothing.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    const std::string stream = AMixedStreamWithNoEpoch();
    Expect(stream.size() > 20000 && !TheApplicationHasAnEpoch(stream), "the mixed stream holds no epoch's command");
    seam.Write(stream);
    Expect(seam.Poll() == stream, "a long mixed stream with no epoch's command is handed on byte for byte");
    Expect(seam.Poll().empty() && seam.at == stream.size(), "in one poll: the gate kept nothing of it");
    Expect(run.asked == 0 && run.said.empty(), "and the run was asked nothing for it");
  }
  {
    // Lines with no epoch, however long: handed on as they come, and the run is asked nothing.
    Run run;
    run.answer = {true, 30000000};
    Gate gate(run.ForTheGate());
    Seam seam(&gate);
    const std::string lines[] = {
        std::string(5000, 'x') + "\n",
        "@" + std::string(5000, 'x') + "\n",
        std::string(9000, '\r') + "q\n",
        "@set-property hmstitcher0 exposure=1\r" + std::string(4200, 'h') + "\n",
    };
    for (const std::string& line : lines) {
      seam.Write(line);
      Expect(seam.Poll() == line, "a long line with no epoch is handed on as it comes: " + std::to_string(line.size()));
    }
    Expect(run.asked == 0 && run.said.empty(), "and the run is asked nothing for such a line");
  }
}

std::string WithoutSpace(const std::string& text) {
  std::string out;
  for (const char c : text)
    if (!g_ascii_isspace(c))
      out.push_back(c);
  return out;
}

std::string Read(const char* path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

// How often `part` stands in `code`, both without their space.
int Times(const std::string& code, const std::string& part) {
  int times = 0;
  for (size_t at = code.find(part); at != std::string::npos; at = code.find(part, at + 1))
    ++times;
  return times;
}

// The handler's trim, which each of the three parsers calls: blanks and tabs, and nothing else.
const char kTrim[] = R"(std::string trim_ascii(std::string value) {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string::npos) {
    return "";
  }
  const auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}
)";

const char kSetProperty[] = R"(bool parse_runtime_set_property(
    const std::string& line,
    std::string* element_name,
    std::string* property_name,
    std::string* value) {
  constexpr absl::string_view kCommand = "set-property";
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  std::string rest = trim_ascii(trimmed.substr(kCommand.size()));
  const size_t element_end = rest.find_first_of(" \t");
  if (element_end == std::string::npos) {
    return false;
  }
  *element_name = rest.substr(0, element_end);
  rest = trim_ascii(rest.substr(element_end + 1));
  const size_t equals = rest.find('=');
  if (equals == std::string::npos || equals == 0) {
    return false;
  }
  *property_name = trim_ascii(rest.substr(0, equals));
  *value = trim_ascii(rest.substr(equals + 1));
  return !element_name->empty() && !property_name->empty();
}
)";

const char kSetProperties[] = R"(bool parse_runtime_set_properties(
    const std::string& line,
    std::vector<std::tuple<std::string, std::string, std::string>>* assignments) {
  constexpr absl::string_view kCommand = "set-properties";
  const std::string trimmed = trim_ascii(line);
  if (!assignments || trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  assignments->clear();
  for (absl::string_view item_view : absl::StrSplit(trim_ascii(trimmed.substr(kCommand.size())), ';')) {
    const std::string item(item_view);
    std::string element_name;
    std::string property_name;
    std::string value;
    if (!parse_runtime_set_property("set-property " + item, &element_name, &property_name, &value)) {
      assignments->clear();
      return false;
    }
    assignments->emplace_back(std::move(element_name), std::move(property_name), std::move(value));
  }
  return !assignments->empty();
}
)";

const char kInspectorCommand[] = R"(bool parse_inspector_command(const std::string& line, InspectorCommand* command) {
  if (!command) {
    return false;
  }
  std::istringstream input(trim_ascii(line));
  std::string verb;
  std::string request_id;
  std::string stage;
  std::string generation;
  std::string app_index;
  std::string path;
  std::string property;
  std::string value;
  std::string extra;
  input >> verb >> request_id >> stage >> generation;
  gint64 parsed_stage = 0;
  if (!parse_uint64_strict(request_id, &command->request_id) || command->request_id == 0 ||
      command->request_id > G_MAXINT64 || !parse_int64_strict(stage, &parsed_stage) ||
      parsed_stage < std::numeric_limits<long>::min() || parsed_stage > std::numeric_limits<long>::max() ||
      !parse_uint64_strict(generation, &command->generation) || command->generation == 0 ||
      command->generation > G_MAXINT64) {
    return false;
  }
  command->stage = static_cast<long>(parsed_stage);
  if (verb == "inspect-pipeline") {
    command->kind = InspectorCommandKind::kGraph;
    return !(input >> extra);
  }
  input >> app_index >> path;
  guint64 parsed_app_index = 0;
  if (!parse_uint64_strict(app_index, &parsed_app_index) || parsed_app_index > std::numeric_limits<size_t>::max() ||
      !decode_inspector_token(path, &command->element_path)) {
    return false;
  }
  command->app_index = static_cast<size_t>(parsed_app_index);
  if (verb == "inspect-properties") {
    command->kind = InspectorCommandKind::kProperties;
    return !(input >> extra);
  }
  if (verb != "inspect-set-property") {
    return false;
  }
  input >> property >> value;
  command->kind = InspectorCommandKind::kSetProperty;
  return decode_inspector_token(property, &command->property_name) && decode_inspector_token(value, &command->value) &&
      !(input >> extra);
}
)";

const char kEditable[] = R"(bool inspector_property_editable(const hm::pipeline::GstPropertyInfo& property) {
  // The inspector intentionally exposes a much narrower write surface than
  // GObject's G_PARAM_WRITABLE bit. Only readable scalar properties whose
  // plugin explicitly advertises GST_PARAM_MUTABLE_PLAYING can be edited.
  // Strings, flags, secrets, construct-time and restart-required properties
  // remain observational even if their setters technically exist.
  return property.readable && property.live_writable && !property.secret && !property.unsafe && !property.flags &&
      property.control_kind != hm::pipeline::RuntimeControlKind::Text;
}
)";

const char kReadLine[] = R"(bool PipelineApplication::read_runtime_command_line(std::string* line) {
  char c = 0;
  while (read_stdin_char(&c)) {
    if (c == '\n' || c == '\r') {
      if (line) {
        *line = runtime_command_buffer_;
      }
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return true;
    }
    if (runtime_command_buffer_.size() >= 4096) {
      g_printerr("runtime command failed: command too long\n");
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return false;
    }
    runtime_command_buffer_.push_back(c);
  }
  return false;
}
)";

const char kReadChar[] = R"(bool PipelineApplication::read_stdin_char(char* out) const {
  // This runs on the main loop's timer. A Stop that is handled during the poll
  // must find the loop still turning: check_for_interrupt acts on it from there.
  return hm::application::TakeCommandByte(out);
}
)";

const char kPoll[] = R"(  char c = 0;
  if (runtime_command_active_) {
    std::string line;
    if (read_runtime_command_line(&line)) {
      handle_runtime_command_line(line);
    }
    return TRUE;
  }
  if (!read_stdin_char(&c))
    return TRUE;
)";

// The poll between its read of a byte and the key `@`: what it does with a byte that is no command's. One key
// takes the byte behind it for its own (`c`, with the sample's tiled display on: the next byte is the
// selection's, whatever it is), which is why the gate asks of every `@` and not of the first alone.
const char kKeys[] = R"(  g_print("\n");

  if (config_selection_active_) {
    config_selection_active_ = false;
    if (c >= '0' && c <= '9') {
      rcfg_ = c - '0';
      if (rcfg_ < app_ctx.size()) {
        g_print("--selecting config  %d--\n", rcfg_);
      } else {
        g_print("--selected config file %d out of bound, reenter\n", rcfg_);
        rcfg_ = 0;
      }
    } else {
      g_print("--config selection cancelled--\n");
    }
    return TRUE;
  }

  gint source_id = -1;
  GstElement* tiler = (app_ctx[rcfg_]) ? app_ctx[rcfg_]->pipeline.tiled_display_bin.tiler : nullptr;
  if (app_ctx[rcfg_] && app_ctx[rcfg_]->config.tiled_display_config.enable && tiler) {
    g_object_get(G_OBJECT(tiler), "show-source", &source_id, nullptr);
    if (selecting_) {
      if (!rrowsel_) {
        if (c >= '0' && c <= '9') {
          rrow_ = c - '0';
          if (rrow_ < app_ctx[rcfg_]->config.tiled_display_config.rows) {
            g_print("--selecting source  row %d--\n", rrow_);
            rrowsel_ = TRUE;
          } else {
            g_print("--selected source  row %d out of bound, reenter\n", rrow_);
          }
        }
      } else {
        if (c >= '0' && c <= '9') {
          unsigned int tile_num_columns = app_ctx[rcfg_]->config.tiled_display_config.columns;
          rcol_ = c - '0';
          if (rcol_ < tile_num_columns) {
            selecting_ = FALSE;
            rrowsel_ = FALSE;
            source_id = tile_num_columns * rrow_ + rcol_;
            g_print("--selecting source  col %d sou=%d--\n", rcol_, source_id);
            if (source_id >= (gint)app_ctx[rcfg_]->config.num_source_sub_bins)
              source_id = -1;
            else {
              app_ctx[rcfg_]->show_bbox_text = TRUE;
              app_ctx[rcfg_]->active_source_index = source_id;
              g_object_set(G_OBJECT(tiler), "show-source", source_id, nullptr);
            }
          } else {
            g_print("--selected source  col %d out of bound, reenter\n", rcol_);
          }
        }
      }
    }
  }
  switch (c) {
)";

const char kCommandKey[] = R"(    case '@':
      runtime_command_active_ = true;
      runtime_command_buffer_.clear();
      {
        std::string line;
        if (read_runtime_command_line(&line)) {
          handle_runtime_command_line(line);
        }
      }
      break;
)";

// The handler's last two questions (handle_runtime_command_line): the group form, then the single one. What
// the handler says of a line that is neither, its list of every command, stands between the two and is not
// held: a command that joins that list changes nothing here.
const char kDispatchGroup[] = R"(  std::vector<std::tuple<std::string, std::string, std::string>> assignments;
  if (parse_runtime_set_properties(line, &assignments)) {
    if (web_rotation_ && web_rotation_->pending()) {
      g_printerr("runtime command failed: rotation-pending\n");
      return false;
    }
    return set_element_properties_runtime(assignments);
  }
  std::string element_name;
  std::string property_name;
  std::string value;
  if (!parse_runtime_set_property(line, &element_name, &property_name, &value)) {
)";

const char kDispatchSingle[] = R"(    return false;
  }
  if (web_rotation_ && web_rotation_->pending()) {
    g_printerr("runtime command failed: rotation-pending\n");
    return false;
  }
  return set_element_property_runtime(element_name, property_name, value);
}
)";

const char kAllowlist[] =
    R"(inline bool is_allowlisted_runtime_property(std::string_view element_name, std::string_view property_name) {
  return (element_name == "hmstitcher0" &&
          (property_name == "stitched-output-epoch" || property_name == "shadow-lift" ||
           property_name == "shadow-lift-black-point" || property_name == "exposure")) ||
      (element_name == "dsplaytracker0" &&
       (property_name == "draw" || property_name == "runtime-tuning-config-file" ||
        property_name == "fixed-edge-rotation-angle" || property_name == "fixed-edge-rotation-angle-left" ||
        property_name == "fixed-edge-rotation-angle-right" || property_name == "dynamic-acceleration-scaling")) ||
      ((element_name == "playcropper0" || element_name == "playcropper") &&
       (property_name == "fixed-edge-rotation-angle" || property_name == "fixed-edge-rotation-angle-left" ||
        property_name == "fixed-edge-rotation-angle-right" || property_name == "shadow-lift" ||
        property_name == "shadow-lift-black-point" || property_name == "exposure" ||
        property_name == "scoreboard-perspective-polygon" || property_name == "scoreboard-position" ||
        property_name == "scoreboard-reselect" ||
        // Which analytics layers Program bakes. Drawing only: it selects among
        // results the models already produced, and enabling a layer mid-run
        // starts no model and changes no inference schedule.
        property_name == "player-drawing-layers")) ||
      ((element_name == "program_gpu_preview_sink" || element_name == "stitched_gpu_preview_sink" ||
        element_name == "hmstitcher_preview_sink") &&
       (property_name == "show-player-tracking" || property_name == "show-play-tracking" ||
        property_name == "show-rink-mask" || property_name == "player-drawing-layers"));
}
)";

// The application's own text of what the recognizer and the gate were written against. A change of one of
// these is read here first and carried to EpochGate.cpp in the same change: which lines the handler takes
// for a command that sets a property, which elements and properties its list admits, what the Pipeline tab
// may set, in which order the handler asks, and that the poll asks the seam for a byte at every tick.
void TestTheApplicationsText(const char* application, const char* allowlist) {
  const std::string code = WithoutSpace(Read(application));
  const std::string list = WithoutSpace(Read(allowlist));
  Expect(!code.empty(), std::string("the application's source is read: ") + application);
  Expect(!list.empty(), std::string("the list of live properties is read: ") + allowlist);
  const std::pair<const char*, const char*> held[] = {
      {"the trim the three parsers call: blanks and tabs alone (trim_ascii)", kTrim},
      {"the single form's parser (parse_runtime_set_property)", kSetProperty},
      {"the group form's parser (parse_runtime_set_properties)", kSetProperties},
      {"the Pipeline tab's parser (parse_inspector_command)", kInspectorCommand},
      {"the Pipeline tab's rule for a property it may set (inspector_property_editable)", kEditable},
      {"the reading of a command's line, which ends at a line feed or a carriage return "
       "(read_runtime_command_line)",
       kReadLine},
      {"the one place the application takes a byte of its input (read_stdin_char)", kReadChar},
      {"the poll: a byte is asked for at every tick, in a command or outside one (event_thread_func)", kPoll},
      {"what the poll does with a byte that is no command's, a key that takes the next byte among it "
       "(event_thread_func)",
       kKeys},
      {"a command begins at an `@` (event_thread_func)", kCommandKey},
      {"the handler's question for the group form, ahead of the single one's (handle_runtime_command_line)",
       kDispatchGroup},
      {"the handler's last question, the single form's (handle_runtime_command_line)", kDispatchSingle},
  };
  for (const auto& [what, text] : held)
    Expect(Times(code, WithoutSpace(text)) == 1, std::string("the application has, once, ") + what);
  Expect(
      Times(list, WithoutSpace(kAllowlist)) == 1,
      "the list of live properties is the one the rows were written against");
  // The poll is held whole from its first line to the key `@`: the three texts stand one behind the other.
  Expect(
      Times(code, WithoutSpace(kPoll) + WithoutSpace(kKeys) + WithoutSpace(kCommandKey)) == 1,
      "the poll's three texts stand one behind the other: nothing reads a byte between them");
  // The places that set a property while a graph runs, and the ones that name the epoch's property: a new
  // one, as a new command that sets the stitcher's epoch would be, is read here first. Counted in the
  // application's file: the two setters' definitions and calls (the handler's two text forms, the Pipeline
  // tab's, the browser's rotation, the replay into a pipeline made again), and the property's name (the
  // browser's rotation, the setters' own rules for it, the replay's order, and the corners that are given as
  // the epoch's own, which sets the property without a setter).
  Expect(
      Times(code, "set_element_property_runtime(") == 4,
      "the application defines set_element_property_runtime and calls it in three places: " +
          std::to_string(Times(code, "set_element_property_runtime(")));
  Expect(
      Times(code, "set_element_properties_runtime(") == 5,
      "the application defines set_element_properties_runtime and calls it in four places: " +
          std::to_string(Times(code, "set_element_properties_runtime(")));
  Expect(
      Times(code, "\"stitched-output-epoch\"") == 10,
      "the application names the epoch's property in ten places: " +
          std::to_string(Times(code, "\"stitched-output-epoch\"")));
  // Both forms ask the list before anything is set, with the names as the command wrote them.
  Expect(
      Times(
          code,
          WithoutSpace(
              "if (!replaying_runtime_properties_ && "
              "!hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {")) == 1,
      "the single form asks the list of live properties with the command's own names");
  Expect(
      Times(
          code,
          WithoutSpace(
              "for (const auto& [element_name, property_name, value] : assignments) { if "
              "(!hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {")) == 1,
      "the group form asks it for every assignment");
  // The Pipeline tab sets a property only where its rule admits it, and the rule admits no text property.
  Expect(
      Times(code, WithoutSpace("if (property == properties->end() || !inspector_property_editable(*property)) {")) == 1,
      "the Pipeline tab's set asks its rule before it sets");
  Expect(
      Times(WithoutSpace(kEditable), WithoutSpace("property.control_kind != hm::pipeline::RuntimeControlKind::Text")) ==
          1,
      "and the rule admits no text property, which the epoch's is");
  // The handler asks for the Pipeline tab's commands before the two text forms.
  const size_t inspector = code.find(WithoutSpace("if (trimmed_line.rfind(\"inspect-\", 0) == 0) {"));
  const size_t group_form = code.find(WithoutSpace(kDispatchGroup));
  const size_t single_form = code.find(WithoutSpace(kDispatchSingle));
  Expect(
      inspector != std::string::npos && group_form != std::string::npos && single_form != std::string::npos &&
          inspector < group_form && group_form < single_form,
      "the handler asks for the Pipeline tab's commands before the two text forms, the group form first");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " <PipelineApp.cpp> <RuntimePropertyAllowlist.h>" << std::endl;
    return 2;
  }
  TestTheFormsThatGiveAnEpoch();
  TestTheLinesThatGiveNone();
  TestTheGate();
  TestTheInputAsTheApplicationReadsIt();
  TestTheApplicationsText(argv[1], argv[2]);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
